#include "PCH.h"

#include "Render.h"

#include <map>

namespace Render
{
	namespace
	{
		using Key = std::array<int, 3>;

		struct Entry
		{
			std::weak_ptr<Wav::Info> owner;  // guards against a rescan reusing the address
			Key                      key{};
			Buffer                   data;
		};

		std::mutex                                       g_lock;
		std::unordered_map<const Wav::Info*, Entry>      g_cache;

		// pitch marks of each shaped buffer (for identity-preserving pitch/time)
		struct MarksEntry
		{
			std::weak_ptr<const std::vector<float>> owner;
			std::shared_ptr<const Dsp::PitchMarks>  marks;
		};
		std::unordered_map<const std::vector<float>*, MarksEntry> g_marks;

		std::shared_ptr<const Dsp::PitchMarks> MarksFor(const Buffer& a_buf, std::uint32_t a_sr)
		{
			{
				std::scoped_lock lock{ g_lock };
				if (auto it = g_marks.find(a_buf.get()); it != g_marks.end() && it->second.owner.lock() == a_buf) {
					return it->second.marks;
				}
			}
			auto marks = std::make_shared<const Dsp::PitchMarks>(Dsp::AnalyzePitch(*a_buf, a_sr));
			std::scoped_lock lock{ g_lock };
			if (g_marks.size() > 4096) {  // drop entries whose buffers are gone
				std::erase_if(g_marks, [](const auto& a_e) { return a_e.second.owner.expired(); });
			}
			g_marks[a_buf.get()] = MarksEntry{ a_buf, marks };
			return marks;
		}
		std::atomic<std::uint64_t>                       g_warmGeneration{ 0 };

		Key MakeKey(const Dsp::Character& a_c)
		{
			auto q = [](float a_v) { return static_cast<int>(std::lround(a_v * 100.0f)); };
			return { q(a_c.throat), q(a_c.breath), q(a_c.brightness) };
		}

		Dsp::Character FromKey(const Key& a_k)
		{
			return { a_k[0] / 100.0f, a_k[1] / 100.0f, a_k[2] / 100.0f };
		}
	}

	Buffer Shaped(const std::shared_ptr<Wav::Info>& a_wav, const Dsp::Character& a_character)
	{
		if (!a_wav || !a_wav->HasPcm()) {
			return nullptr;
		}
		const auto key = MakeKey(a_character);
		{
			std::scoped_lock lock{ g_lock };
			if (auto it = g_cache.find(a_wav.get());
				it != g_cache.end() && it->second.key == key && it->second.owner.lock() == a_wav) {
				return it->second.data;
			}
		}
		// quantised parameters, so a cached and a fresh render are identical
		auto out = std::make_shared<const std::vector<float>>(Dsp::Shape(a_wav->pcm, a_wav->sampleRate, FromKey(key)));
		std::scoped_lock lock{ g_lock };
		g_cache[a_wav.get()] = Entry{ a_wav, key, out };
		return out;
	}

	Buffer Clip(const Planner::PlannedClip& a_clip, const Dsp::Character& a_character, float a_room, const Contour* a_contour)
	{
		auto shaped = Shaped(a_clip.wav, a_character);
		if (!shaped) {
			return nullptr;
		}
		const bool blend = a_clip.stretch > 1.001f || a_clip.soften > 0.0f;
		const bool repitch = std::fabs(a_clip.pitch - 1.0f) >= 1e-4f || std::fabs(a_clip.pitchEnd - 1.0f) >= 1e-4f || a_clip.tremble > 0.0f;
		const bool room = a_room > 0.0f;
		if (!blend && !repitch && !room) {
			return shaped;
		}
		// pitch and length in one pitch-synchronous pass (TD-PSOLA): the grains keep
		// their shape, so the voice's resonances stay put however the pitch moves
		std::vector<float> out;
		if (a_clip.keepFormants && a_contour && !a_contour->hz.empty()) {
			const auto  marks = MarksFor(shaped, a_clip.wav->sampleRate);
			const float med = Dsp::MedianF0(*marks, a_clip.wav->sampleRate);
			out = Dsp::PitchTimeCurve(*shaped, a_clip.wav->sampleRate, *marks, 0.5f * (a_clip.pitch + a_clip.pitchEnd),
				std::max(1.0f, a_clip.stretch), a_contour->hz, a_contour->hop, med, a_contour->keep);
		} else if (a_clip.keepFormants && (repitch || a_clip.stretch > 1.001f)) {
			const auto marks = MarksFor(shaped, a_clip.wav->sampleRate);
			out = Dsp::PitchTime(*shaped, a_clip.wav->sampleRate, *marks, a_clip.pitch, a_clip.pitchEnd, std::max(1.0f, a_clip.stretch),
				a_clip.tremble);
		} else {
			out = a_clip.stretch > 1.001f ? Dsp::Stretch(*shaped, a_clip.wav->sampleRate, a_clip.stretch) : *shaped;
			if (repitch) {
				out = Dsp::Repitch(out, a_clip.wav->sampleRate, a_clip.pitch, a_clip.pitchEnd, a_clip.tremble);
			}
		}
		Dsp::Soften(out, a_clip.soften);
		if (room) {
			// reverb is linear, so giving each clip its own short tail sounds the same
			// as running the whole line through the room
			Dsp::Room(out, a_clip.wav->sampleRate, a_room);
		}
		return std::make_shared<const std::vector<float>>(std::move(out));
	}

	Buffer BreathIn(const Planner::Breath& a_breath, std::uint32_t a_sampleRate, std::uint32_t a_seed)
	{
		auto air = Dsp::Inhale(a_sampleRate, a_breath.length, a_seed);
		for (auto& v : air) {
			v *= a_breath.level;
		}
		return std::make_shared<const std::vector<float>>(std::move(air));
	}

	namespace
	{
		struct Placed
		{
			const Planner::PlannedClip* clip = nullptr;
			std::vector<float>          samples;  // at the mix rate, scaled by clip.volume (and the peak taming)
			std::size_t                 start = 0;
		};

		// Lower peaks without touching any syllable's inside: every babble syllable's
		// whole gain is nudged toward the average peak of its phrase (a share of the
		// distance in dB: 30 % at hum 0.6, 50 % at hum 1). The loudest syllables come down, the
		// softest come up a little; stress keeps most of its contrast, and the
		// colour of each syllable stays exactly as recorded.
		void TamePeaks(std::vector<Placed>& a_placed, std::uint32_t a_sr, float a_amount)
		{
			const float k = 0.5f * a_amount;
			if (k <= 0.0f) {
				return;
			}
			const std::size_t hop = std::max<std::size_t>(1, a_sr / 100);  // 10 ms
			std::vector<float> peakDb(a_placed.size(), -200.0f);
			for (std::size_t i = 0; i < a_placed.size(); ++i) {
				const auto& s = a_placed[i].samples;
				float       pk = 0.0f;
				for (std::size_t f = 0; f + hop <= s.size(); f += hop / 2) {
					double acc = 0.0;
					for (std::size_t j = 0; j < hop; ++j) {
						acc += static_cast<double>(s[f + j]) * s[f + j];
					}
					pk = std::max(pk, static_cast<float>(std::sqrt(acc / static_cast<double>(hop))));
				}
				peakDb[i] = 20.0f * std::log10(pk + 1e-9f);
			}
			std::map<int, std::pair<float, int>> phrase;  // phrase -> (sum dB, count)
			for (std::size_t i = 0; i < a_placed.size(); ++i) {
				if (const int p = a_placed[i].clip->phrase; p >= 0) {
					phrase[p].first += peakDb[i];
					++phrase[p].second;
				}
			}
			for (std::size_t i = 0; i < a_placed.size(); ++i) {
				const int p = a_placed[i].clip->phrase;
				if (p < 0 || phrase[p].second < 2) {
					continue;
				}
				const float mean = phrase[p].first / static_cast<float>(phrase[p].second);
				const float g = std::pow(10.0f, std::clamp(-k * (peakDb[i] - mean), -6.0f, 4.0f) / 20.0f);
				for (auto& v : a_placed[i].samples) {
					v *= g;
				}
			}
		}

		// the loud centre of a clip: (peak position, core begin, core end)
		std::tuple<std::size_t, std::size_t, std::size_t> Core(const std::vector<float>& a_x, std::uint32_t a_sr)
		{
			const std::size_t hop = std::max<std::size_t>(1, a_sr / 200);  // 5 ms
			const std::size_t n = a_x.size() / hop;
			if (n < 3) {
				return { a_x.size() / 2, 0, a_x.size() };
			}
			std::vector<float> env(n);
			for (std::size_t i = 0; i < n; ++i) {
				double acc = 0.0;
				for (std::size_t j = 0; j < hop; ++j) {
					acc += static_cast<double>(a_x[i * hop + j]) * a_x[i * hop + j];
				}
				env[i] = static_cast<float>(std::sqrt(acc / static_cast<double>(hop)));
			}
			const auto  pk = static_cast<std::size_t>(std::max_element(env.begin(), env.end()) - env.begin());
			const float gate = env[pk] * 0.45f;
			std::size_t lo = pk, hi = pk;
			while (lo > 0 && env[lo - 1] > gate) {
				--lo;
			}
			while (hi + 1 < n && env[hi + 1] > gate) {
				++hi;
			}
			// 40..150 ms of steady voice to sustain
			const std::size_t minLen = static_cast<std::size_t>(0.04f * static_cast<float>(a_sr)) / hop;
			const std::size_t maxLen = static_cast<std::size_t>(0.15f * static_cast<float>(a_sr)) / hop;
			while (hi - lo + 1 < minLen && (lo > 0 || hi + 1 < n)) {
				if (lo > 0) {
					--lo;
				}
				if (hi + 1 < n && hi - lo + 1 < minLen) {
					++hi;
				}
			}
			if (hi - lo + 1 > maxLen) {
				lo = pk > maxLen / 2 ? pk - maxLen / 2 : 0;
				hi = std::min(n - 1, lo + maxLen - 1);
			}
			return { pk * hop + hop / 2, lo * hop, std::min(a_x.size(), (hi + 1) * hop) };
		}

		// moving RMS over a centred window, per sample
		std::vector<float> MovingRms(const std::vector<float>& a_x, std::size_t a_half)
		{
			const std::size_t   n = a_x.size();
			std::vector<double> c(n + 1, 0.0);
			for (std::size_t i = 0; i < n; ++i) {
				c[i + 1] = c[i] + static_cast<double>(a_x[i]) * a_x[i];
			}
			std::vector<float> e(n);
			for (std::size_t i = 0; i < n; ++i) {
				const std::size_t lo = i > a_half ? i - a_half : 0, hi = std::min(n, i + a_half + 1);
				e[i] = static_cast<float>(std::sqrt(std::max(0.0, (c[hi] - c[lo]) / static_cast<double>(hi - lo))));
			}
			return e;
		}

		// the pitch period of a steady grain, in samples (0 if it isn't voiced)
		std::size_t Period(const std::vector<float>& a_x, std::uint32_t a_sr)
		{
			const std::size_t lo = a_sr / 500, hi = std::min<std::size_t>(a_sr / 65, a_x.size() / 2);
			if (hi <= lo + 2) {
				return 0;
			}
			std::vector<float> ncc(hi + 1, 0.0f);
			float              best = 0.0f;
			for (std::size_t lag = lo; lag <= hi; ++lag) {
				double            num = 0.0, e0 = 0.0, e1 = 0.0;
				const std::size_t span = std::min(a_x.size() - lag, static_cast<std::size_t>(a_sr) * 45 / 1000);
				for (std::size_t i = 0; i < span; i += 2) {
					num += static_cast<double>(a_x[i]) * a_x[i + lag];
					e0 += static_cast<double>(a_x[i]) * a_x[i];
					e1 += static_cast<double>(a_x[i + lag]) * a_x[i + lag];
				}
				ncc[lag] = static_cast<float>(num / std::sqrt(e0 * e1 + 1e-12));
				best = std::max(best, ncc[lag]);
			}
			if (best < 0.5f) {
				return 0;
			}
			// the shortest lag that is nearly as good as the best: avoids octave errors
			for (std::size_t lag = lo + 1; lag < hi; ++lag) {
				if (ncc[lag] >= 0.9f * best && ncc[lag] >= ncc[lag - 1] && ncc[lag] >= ncc[lag + 1]) {
					return lag;
				}
			}
			return 0;
		}

		// One half of a bridge: the steady grain of a syllable sustained over a_len
		// samples, gliding from pitch ratio a_p0 to a_p1, built pitch-synchronously
		// (PSOLA): two-period windows around the grain's pitch marks are laid down
		// one (glided) period apart. Splices always fall on period boundaries, so
		// there's no roughness or sub-harmonic buzz, and changing the spacing moves
		// the pitch without moving the voice's resonances.
		// It is phase-locked to the syllable it grows out of: the grain mark nearest
		// a_anchorGrain lands at output sample a_anchorOut, and the half is built
		// away from there (forward for the half leaving a syllable, backward for the
		// half arriving at one), so it reinforces that syllable's own waveform where
		// they overlap instead of partly cancelling it. The read position sweeps
		// across the grain, so it keeps small natural changes instead of looping
		// one frozen period.
		std::vector<float> HalfBridge(const std::vector<float>& a_grain, std::uint32_t a_sr, std::size_t a_len, float a_p0, float a_p1,
			std::size_t a_anchorGrain, float a_anchorOut, bool a_forward)
		{
			std::vector<float> out(a_len, 0.0f), norm(a_len, 0.0f);
			const std::size_t  T = Period(a_grain, a_sr);
			if (T == 0 || a_grain.size() < 3 * T) {
				return out;  // unvoiced: no bridge
			}
			// pitch marks: start at the strongest peak in the first period; each next
			// mark is where the waveform best repeats the previous period
			std::size_t m0 = 0;
			float       pk = 0.0f;
			for (std::size_t i = T; i < 2 * T; ++i) {
				if (std::fabs(a_grain[i]) > pk) {
					pk = std::fabs(a_grain[i]);
					m0 = i;
				}
			}
			std::vector<std::size_t> marks{ m0 };
			const std::size_t        r = std::max<std::size_t>(1, T / 8);
			while (true) {
				const std::size_t prev = marks.back();
				const std::size_t guess = prev + T;
				if (guess + r + T / 2 >= a_grain.size() || guess + T + r >= a_grain.size()) {
					break;
				}
				std::size_t best = guess;
				double      bv = -1e30;
				for (std::size_t c = guess - r; c <= guess + r; ++c) {
					double acc = 0.0;
					for (std::size_t i = 0; i < T; i += 2) {
						acc += static_cast<double>(a_grain[prev - T / 2 + i]) * a_grain[c - T / 2 + i];
					}
					if (acc > bv) {
						bv = acc;
						best = c;
					}
				}
				marks.push_back(best);
			}
			// marks need a full period of room either side
			std::erase_if(marks, [&](std::size_t m) { return m < T || m + T >= a_grain.size(); });
			if (marks.size() < 2) {
				return out;
			}
			std::size_t ai = 0;
			for (std::size_t k = 1; k < marks.size(); ++k) {
				if (std::abs(static_cast<long long>(marks[k]) - static_cast<long long>(a_anchorGrain)) <
					std::abs(static_cast<long long>(marks[ai]) - static_cast<long long>(a_anchorGrain))) {
					ai = k;
				}
			}
			std::vector<float> win(2 * T + 1);
			for (std::size_t i = 0; i <= 2 * T; ++i) {
				win[i] = 0.5f - 0.5f * std::cos(3.14159265f * static_cast<float>(i) / static_cast<float>(T));
			}
			// one sweep across the marks over the half, bouncing at the ends
			const float approxMarks = static_cast<float>(a_len) * 0.5f * (a_p0 + a_p1) / static_cast<float>(T);
			const int   every = std::max(1, static_cast<int>(approxMarks / static_cast<float>(marks.size())));
			int         idx = static_cast<int>(ai), dir = a_forward ? 1 : -1, count = 0;

			auto place = [&](float a_t) {
				const std::size_t    mk = marks[static_cast<std::size_t>(idx)];
				const auto           centre = static_cast<std::ptrdiff_t>(std::lround(a_t));
				for (std::size_t i = 0; i <= 2 * T; ++i) {
					const std::ptrdiff_t src = static_cast<std::ptrdiff_t>(mk) - static_cast<std::ptrdiff_t>(T) + static_cast<std::ptrdiff_t>(i);
					const std::ptrdiff_t dst = centre - static_cast<std::ptrdiff_t>(T) + static_cast<std::ptrdiff_t>(i);
					if (dst < 0 || dst >= static_cast<std::ptrdiff_t>(a_len)) {
						continue;
					}
					out[static_cast<std::size_t>(dst)] += a_grain[static_cast<std::size_t>(src)] * win[i];
					norm[static_cast<std::size_t>(dst)] += win[i];
				}
				if (++count % every == 0 && marks.size() > 1) {
					if (idx + dir < 0 || idx + dir >= static_cast<int>(marks.size())) {
						dir = -dir;
					}
					idx += dir;
				}
			};
			auto ratioAt = [&](float a_t) {
				const float u = std::clamp(a_t / static_cast<float>(a_len), 0.0f, 1.0f);
				return std::max(0.5f, a_p0 + (a_p1 - a_p0) * u);
			};
			const float lenF = static_cast<float>(a_len);
			// the chosen mark sits this far from the anchor in the syllable itself
			const float start = a_anchorOut + (static_cast<float>(marks[ai]) - static_cast<float>(a_anchorGrain));
			if (a_forward) {
				for (float t = start; t < lenF + static_cast<float>(T); t += static_cast<float>(T) / ratioAt(t)) {
					place(t);
				}
			} else {
				for (float t = start; t > -static_cast<float>(T); t -= static_cast<float>(T) / ratioAt(t)) {
					place(t);
				}
			}
			for (std::size_t j = 0; j < a_len; ++j) {
				out[j] /= std::max(norm[j], 0.5f);
			}
			// even out most of the remaining loudness wobble (in dB); the rest stays
			const auto env = MovingRms(out, std::max<std::size_t>(8, a_sr / 100));  // 20 ms
			float      mean = 0.0f;
			for (float e : env) {
				mean += e;
			}
			mean /= static_cast<float>(std::max<std::size_t>(1, a_len));
			for (std::size_t j = 0; j < a_len; ++j) {
				out[j] *= std::pow(mean / std::max(env[j], mean * 0.2f), 0.7f);
			}
			return out;
		}

		// The hum joins the syllables of a phrase. Between two neighbouring peaks
		// the voice keeps sounding: A's steady centre is carried forward (stretched,
		// pitch kept) to the middle of the gap while gliding halfway to B's pitch,
		// and B's steady centre is carried back from its peak the same way; the two
		// halves crossfade in the middle. Nothing is filtered, so the bridge keeps
		// the voice's own colour.
		// The bridge only fills what's missing: it is shaped so the line never drops
		// more than a floor below the neighbouring peaks (14 dB at hum 0 .. 5 dB at
		// hum 1). Where the syllables are still sounding, it stays out of the way,
		// so it adds no energy (and no new bumps) where there's already voice.
		void AddHum(std::vector<float>& a_out, const std::vector<Placed>& a_placed, std::uint32_t a_sr, float a_hum)
		{
			const float sr = static_cast<float>(a_sr);
			const auto  xf = static_cast<std::size_t>(0.03f * sr);         // crossfade of the halves
			const auto  edge = static_cast<std::size_t>(0.012f * sr);      // fade at the peaks
			const float floorDb = 9.0f - 5.5f * a_hum;  // how far below its peaks the line may dip: 9 dB .. 3.5 dB
			const auto  env = MovingRms(a_out, std::max<std::size_t>(8, static_cast<std::size_t>(0.005f * sr)));  // the line as it is (10 ms)
			std::vector<float> add(a_out.size(), 0.0f);

			for (std::size_t i = 0; i + 1 < a_placed.size(); ++i) {
				const auto& A = a_placed[i];
				const auto& B = a_placed[i + 1];
				if (A.clip->phrase < 0 || A.clip->phrase != B.clip->phrase || A.samples.empty() || B.samples.empty()) {
					continue;
				}
				const auto [pkA, loA, hiA] = Core(A.samples, a_sr);
				const auto [pkB, loB, hiB] = Core(B.samples, a_sr);
				const std::size_t tA = A.start + pkA, tB = B.start + pkB;
				if (tB <= tA + static_cast<std::size_t>(0.03f * sr) || tB >= env.size()) {
					continue;
				}
				// how far the line actually dips between the peaks
				const float levA = env[tA], levB = env[tB];
				float       lowest = levA;
				for (std::size_t j = tA; j <= tB; ++j) {
					lowest = std::min(lowest, env[j]);
				}
				const float peakLow = std::min(levA, levB);
				if (lowest >= peakLow * std::pow(10.0f, -floorDb / 20.0f)) {
					continue;  // already joined
				}

				const std::size_t gap = tB - tA;
				const std::size_t mid = gap / 2;
				const float       ratio = std::clamp(B.clip->pitch / std::max(0.01f, A.clip->pitchEnd), 0.75f, 1.35f);
				const float       half = std::sqrt(ratio);
				std::vector<float> gA(A.samples.begin() + static_cast<std::ptrdiff_t>(loA), A.samples.begin() + static_cast<std::ptrdiff_t>(hiA));
				std::vector<float> gB(B.samples.begin() + static_cast<std::ptrdiff_t>(loB), B.samples.begin() + static_cast<std::ptrdiff_t>(hiB));
				if (gA.size() < 64 || gB.size() < 64) {
					continue;
				}
				// A forward: tA .. mid + xf/2, gliding 1 -> sqrt(ratio)
				const std::size_t lenA = std::min(gap, mid + xf / 2);
				// phase-lock: A's grain sits at A.start + loA in the line; the half starts at tA
				auto hA = HalfBridge(gA, a_sr, lenA, 1.0f, half, pkA - loA, 0.0f, true);
				// B backward: mid - xf/2 .. tB, gliding 1/sqrt(ratio) -> 1
				const std::size_t startB = mid > xf / 2 ? mid - xf / 2 : 0;
				const std::size_t lenB = gap - startB;
				// B's peak (tB) is at the very end of this half
				auto hB = HalfBridge(gB, a_sr, lenB, 1.0f / half, 1.0f, pkB - loB, static_cast<float>(lenB), false);

				std::vector<float> bridge(gap, 0.0f);
				for (std::size_t j = 0; j < lenA; ++j) {
					float w = 1.0f;
					if (j + xf > lenA) {
						w = 0.5f + 0.5f * std::cos(3.14159265f * static_cast<float>(j + xf - lenA) / static_cast<float>(xf));
					}
					bridge[j] += hA[j] * w;
				}
				for (std::size_t j = 0; j < lenB; ++j) {
					float w = 1.0f;
					if (j < xf) {
						w = 0.5f - 0.5f * std::cos(3.14159265f * static_cast<float>(j) / static_cast<float>(xf));
					}
					bridge[startB + j] += hB[j] * w;
				}
				const auto benv = MovingRms(bridge, std::max<std::size_t>(8, static_cast<std::size_t>(0.005f * sr)));

				// fill the deficit under a floor that slides (in dB) from A's peak to B's
				std::vector<float> g(gap, 0.0f);
				const float        dbA = 20.0f * std::log10(levA + 1e-9f), dbB = 20.0f * std::log10(levB + 1e-9f);
				for (std::size_t j = 0; j < gap; ++j) {
					const float u = static_cast<float>(j) / static_cast<float>(gap);
					const float target = std::pow(10.0f, (dbA + (dbB - dbA) * u - floorDb) / 20.0f);
					const float have = env[tA + j];
					const float need = target > have ? std::sqrt(target * target - have * have) : 0.0f;
					g[j] = need / std::max(benv[j], 1e-6f);
				}
				// smooth the gain (~15 ms), fade in/out at the peaks
				const auto sm = std::max<std::size_t>(4, static_cast<std::size_t>(0.006f * sr));
				std::vector<float> gs(gap, 0.0f);
				double             acc = 0.0;
				for (std::size_t j = 0; j < gap + sm; ++j) {
					if (j < gap) {
						acc += g[j];
					}
					if (j >= 2 * sm) {
						acc -= g[j - 2 * sm];
					}
					if (j >= sm) {
						gs[j - sm] = static_cast<float>(acc / static_cast<double>(std::min(j + 1, 2 * sm)));
					}
				}
				for (std::size_t j = 0; j < gap; ++j) {
					float w = std::min(1.0f, static_cast<float>(std::min(j, gap - 1 - j)) / static_cast<float>(edge));
					w = 0.5f - 0.5f * std::cos(3.14159265f * w);
					add[tA + j] += bridge[j] * std::min(gs[j], 4.0f) * w;
				}
			}
			for (std::size_t j = 0; j < a_out.size(); ++j) {
				a_out[j] += add[j];
			}
		}
	}

	namespace
	{
		// Pitch legato. Each babble syllable was recorded with its own pitch curve, so
		// even with planned glides the pitch resets at every join: the "beep". Here a
		// phrase gets ONE target pitch curve: the planned pitch of each syllable (start
		// and end) placed on the line's timeline at a common base (the median pitch of
		// the phrase's recordings), joined smoothly through the overlaps. Every
		// syllable then follows its stretch of that curve, keeping a little of its own
		// movement. Overlapping syllables now sound at the same pitch where they meet.
		std::vector<std::optional<Contour>> Legato(const Planner::Plan& a_plan)
		{
			std::vector<std::optional<Contour>> res(a_plan.clips.size());
			constexpr float kHop = 0.0025f;
			std::map<int, std::vector<std::size_t>> phrases;
			for (std::size_t i = 0; i < a_plan.clips.size(); ++i) {
				const auto& c = a_plan.clips[i];
				if (a_plan.hum > 0.0f && c.phrase >= 0 && c.keepFormants && !c.reaction && c.wav) {
					phrases[c.phrase].push_back(i);
				}
			}
			for (auto& [ph, idx] : phrases) {
				if (idx.size() < 2) {
					continue;
				}
				std::ranges::sort(idx, {}, [&](std::size_t a_i) { return a_plan.clips[a_i].start; });
				// the voice's base: median of the recordings' own pitch
				std::vector<float> meds;
				std::vector<float> medOf(idx.size(), 0.0f);
				for (std::size_t k = 0; k < idx.size(); ++k) {
					const auto& c = a_plan.clips[idx[k]];
					auto shaped = Shaped(c.wav, a_plan.character);
					if (!shaped) {
						continue;
					}
					medOf[k] = Dsp::MedianF0(*MarksFor(shaped, c.wav->sampleRate), c.wav->sampleRate);
					if (medOf[k] > 0.0f) {
						meds.push_back(medOf[k]);
					}
				}
				if (meds.size() < 2) {
					continue;
				}
				std::ranges::sort(meds);
				const float base = meds[meds.size() / 2];

				// anchors (time, log Hz): each syllable's planned start pitch at a quarter
				// of the way in, its planned end pitch at three quarters
				std::vector<std::pair<float, float>> anchors;
				float t0 = 1e9f, t1 = -1e9f;
				for (std::size_t k = 0; k < idx.size(); ++k) {
					const auto& c = a_plan.clips[idx[k]];
					const float L = c.Length();
					anchors.push_back({ c.start + 0.25f * L, std::log(base * c.pitch) });
					anchors.push_back({ c.start + 0.75f * L, std::log(base * c.pitchEnd) });
					t0 = std::min(t0, c.start);
					t1 = std::max(t1, c.start + L);
				}
				std::ranges::sort(anchors);
				const auto N = static_cast<std::size_t>((t1 - t0) / kHop) + 2;
				std::vector<float> curve(N);
				for (std::size_t j = 0, a = 0; j < N; ++j) {
					const float t = t0 + static_cast<float>(j) * kHop;
					while (a + 1 < anchors.size() && anchors[a + 1].first <= t) {
						++a;
					}
					if (t <= anchors.front().first) {
						curve[j] = anchors.front().second;
					} else if (a + 1 >= anchors.size()) {
						curve[j] = anchors.back().second;
					} else {
						const auto [ta, va] = anchors[a];
						const auto [tb, vb] = anchors[a + 1];
						const float u = tb > ta ? (t - ta) / (tb - ta) : 0.0f;
						curve[j] = va + (vb - va) * (0.5f - 0.5f * std::cos(3.14159265f * u));  // eased, no corners
					}
				}
				// a gentle ~60 ms smoothing so the line moves like one voice
				{
					const int w = static_cast<int>(0.03f / kHop);
					std::vector<float> sm(N);
					for (std::size_t j = 0; j < N; ++j) {
						double acc = 0.0;
						int    cnt = 0;
						for (int d = -w; d <= w; ++d) {
							const auto q = static_cast<std::ptrdiff_t>(j) + d;
							if (q >= 0 && q < static_cast<std::ptrdiff_t>(N)) {
								acc += curve[static_cast<std::size_t>(q)];
								++cnt;
							}
						}
						sm[j] = static_cast<float>(acc / cnt);
					}
					curve.swap(sm);
				}
				for (std::size_t k = 0; k < idx.size(); ++k) {
					const auto& c = a_plan.clips[idx[k]];
					if (medOf[k] <= 0.0f) {
						continue;
					}
					Contour ct;
					ct.hop = kHop;
					const auto M = static_cast<std::size_t>(c.Length() / kHop) + 2;
					ct.hz.resize(M);
					for (std::size_t j = 0; j < M; ++j) {
						const float t = c.start + static_cast<float>(j) * kHop;
						const auto  q = std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>((t - t0) / kHop), 0, static_cast<std::ptrdiff_t>(N) - 1);
						float       hz = std::exp(curve[static_cast<std::size_t>(q)]);
						if (c.tremble > 0.0f) {
							hz *= 1.0f + c.tremble * std::sin(2.0f * 3.14159265f * 6.0f * t);
						}
						ct.hz[j] = hz;
					}
					res[idx[k]] = std::move(ct);
				}
			}
			return res;
		}
	}

	std::vector<float> Mix(const Planner::Plan& a_plan, std::uint32_t a_sampleRate)
	{
		std::vector<float> out(static_cast<std::size_t>((a_plan.length + 0.05f) * static_cast<float>(a_sampleRate)), 0.0f);
		std::vector<Placed> placed;
		placed.reserve(a_plan.clips.size());
		const auto contours = Legato(a_plan);
		for (std::size_t ci = 0; ci < a_plan.clips.size(); ++ci) {
			const auto& c = a_plan.clips[ci];
			auto buf = Clip(c, a_plan.character, 0.0f, contours[ci] ? &*contours[ci] : nullptr);
			if (!buf) {
				continue;
			}
			Placed p{ &c, {}, static_cast<std::size_t>(c.start * static_cast<float>(a_sampleRate)) };
			if (c.wav->sampleRate != a_sampleRate) {
				const float ratio = static_cast<float>(c.wav->sampleRate) / static_cast<float>(a_sampleRate);
				p.samples = Dsp::Repitch(*buf, c.wav->sampleRate, ratio, ratio);
			} else {
				p.samples = *buf;
			}
			for (auto& v : p.samples) {
				v *= c.volume;
			}
			placed.push_back(std::move(p));
		}
		std::ranges::sort(placed, {}, &Placed::start);
		if (a_plan.hum > 0.0f) {
			TamePeaks(placed, a_sampleRate, a_plan.hum);
		}
		for (const auto& p : placed) {
			if (p.start + p.samples.size() > out.size()) {
				out.resize(p.start + p.samples.size(), 0.0f);  // ring-out past the line's end
			}
			for (std::size_t i = 0; i < p.samples.size(); ++i) {
				out[p.start + i] += p.samples[i];
			}
		}
		if (a_plan.hum > 0.0f) {
			AddHum(out, placed, a_sampleRate, a_plan.hum);
		}
		// line-wide flow for babble (processed playback): vowel colour glides over
		// ~100 ms instead of snapping per syllable, and the syllable-rate loud-soft
		// ticking is softened (scaled by Hum, so Hum 0 keeps separate syllables)
		if (a_plan.hum > 0.0f && std::ranges::any_of(a_plan.clips, [](const auto& a_c) { return a_c.phrase >= 0 && a_c.keepFormants; })) {
			Dsp::SmoothColour(out, a_sampleRate, 0.6f, 0.1f);
			Dsp::FlattenPulse(out, a_sampleRate, std::min(0.7f, 0.92f * a_plan.hum));
		}

		// pitch-synchronous resynthesis leaves a faint undertone at half the voice's
		// pitch (a slight gravel); real voices have next to nothing below their
		// fundamental, so a gentle high-pass at ~0.6x the voice's pitch removes it
		// without touching the voice
		{
			std::vector<float> f0s;
			for (const auto& c : a_plan.clips) {
				if (!c.keepFormants || !c.wav) {
					continue;
				}
				if (auto shaped = Shaped(c.wav, a_plan.character)) {
					const float f0 = Dsp::MedianF0(*MarksFor(shaped, c.wav->sampleRate), c.wav->sampleRate);
					if (f0 > 0.0f) {
						f0s.push_back(f0 * 0.5f * (c.pitch + c.pitchEnd));
					}
				}
			}
			if (f0s.size() >= 2) {
				std::ranges::sort(f0s);
				Dsp::HighPass(out, a_sampleRate, 0.6f * f0s[f0s.size() / 4]);  // lower quartile: safe for the low notes
			}
		}

		std::uint32_t seed = 0x9E3779B9u ^ static_cast<std::uint32_t>(a_plan.clips.size() * 2654435761u);
		for (const auto& b : a_plan.breaths) {
			if (b.level <= 0.0f) {
				continue;
			}
			const auto air = BreathIn(b, a_sampleRate, seed++);
			const auto start = static_cast<std::size_t>(b.start * static_cast<float>(a_sampleRate));
			if (start + air->size() > out.size()) {
				out.resize(start + air->size(), 0.0f);
			}
			for (std::size_t i = 0; i < air->size(); ++i) {
				out[start + i] += (*air)[i];
			}
		}

		// the room around it all
		// optional soft focus over the whole line, before the room so the room stays clear
		if (a_plan.blur > 0.0f) {
			Dsp::SpectralBlur(out, a_sampleRate, a_plan.blur);
		}
		Dsp::Room(out, a_sampleRate, a_plan.room);

		float peak = 0.0f;
		for (float v : out) {
			peak = std::max(peak, std::fabs(v));
		}
		if (peak > 0.98f) {
			for (auto& v : out) {
				v *= 0.98f / peak;
			}
		}
		return out;
	}

	void Warm(std::shared_ptr<const VoicePacks::Pack> a_pack, Dsp::Character a_character)
	{
		if (!a_pack) {
			return;
		}
		const auto generation = ++g_warmGeneration;
		std::thread([a_pack = std::move(a_pack), a_character, generation]() {
			for (const auto& list : a_pack->clips) {
				for (const auto& wav : list) {
					if (g_warmGeneration.load() != generation) {
						return;  // the sliders moved again; a newer warm-up is running
					}
					if (auto shaped = Shaped(wav, a_character)) {
						(void)MarksFor(shaped, wav->sampleRate);  // pitch marks ready before the first line
					}
				}
			}
		}).detach();
	}

	void ClearCache()
	{
		++g_warmGeneration;
		std::scoped_lock lock{ g_lock };
		g_cache.clear();
		g_marks.clear();
	}
}
