#include "PCH.h"

#include "Dsp.h"

#include <complex>
#include <numbers>

namespace Dsp
{
	std::vector<float> Stretch(const std::vector<float>& a_in, std::uint32_t a_sampleRate, float a_factor)
	{
		// WSOLA: overlap-add windowed grains read at 1/factor speed, each grain
		// nudged (within a few ms) to where it best continues the previous one,
		// so pitch periods line up and the voice doesn't phase or warble.
		const std::size_t n = a_in.size();
		const auto        frame = static_cast<std::size_t>(a_sampleRate * 0.024);
		if (a_factor < 1.01f || n < frame * 2) {
			return a_in;
		}
		const std::size_t hop = frame / 2;
		const auto        tol = static_cast<std::ptrdiff_t>(a_sampleRate * 0.008);
		const std::size_t outLen = static_cast<std::size_t>(static_cast<double>(n) * a_factor);
		std::vector<float> out(outLen + frame, 0.0f), norm(outLen + frame, 0.0f), win(frame);
		for (std::size_t i = 0; i < frame; ++i) {
			win[i] = 0.5f - 0.5f * std::cos(6.2831853f * static_cast<float>(i) / static_cast<float>(frame));
		}
		std::ptrdiff_t prev = 0;
		for (std::size_t ps = 0; ps + frame <= out.size(); ps += hop) {
			const auto nominal = static_cast<std::ptrdiff_t>(static_cast<double>(ps) / a_factor);
			std::ptrdiff_t pos = nominal;
			if (ps > 0) {
				// the natural continuation of the last grain is the template
				const std::ptrdiff_t natural = prev + static_cast<std::ptrdiff_t>(hop);
				if (natural + static_cast<std::ptrdiff_t>(frame) <= static_cast<std::ptrdiff_t>(n)) {
					double best = -1e30;
					for (std::ptrdiff_t d = -tol; d <= tol; d += 2) {
						const std::ptrdiff_t cand = nominal + d;
						if (cand < 0 || cand + static_cast<std::ptrdiff_t>(frame) > static_cast<std::ptrdiff_t>(n)) {
							continue;
						}
						double acc = 0.0;
						for (std::size_t i = 0; i < frame; i += 2) {
							acc += static_cast<double>(a_in[natural + i]) * a_in[cand + i];
						}
						if (acc > best) {
							best = acc;
							pos = cand;
						}
					}
				}
			}
			if (pos < 0 || pos + static_cast<std::ptrdiff_t>(frame) > static_cast<std::ptrdiff_t>(n)) {
				pos = std::clamp<std::ptrdiff_t>(pos, 0, static_cast<std::ptrdiff_t>(n - frame));
			}
			for (std::size_t i = 0; i < frame; ++i) {
				out[ps + i] += a_in[pos + i] * win[i];
				norm[ps + i] += win[i];
			}
			prev = pos;
		}
		for (std::size_t i = 0; i < out.size(); ++i) {
			out[i] /= std::max(norm[i], 0.5f);  // the very ends just fade, never blow up
		}
		out.resize(outLen);
		return out;
	}

	namespace
	{
		// RBJ biquad
		struct Biquad
		{
			float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;

			static Biquad Make(int a_type, float a_freq, float a_q, float a_sr)
			{
				const float w = 6.2831853f * a_freq / a_sr;
				const float cw = std::cos(w), sw = std::sin(w), alpha = sw / (2.0f * a_q);
				float       b0, b1, b2, a0, a1, a2;
				if (a_type == 0) {  // low-pass
					b0 = (1 - cw) / 2, b1 = 1 - cw, b2 = (1 - cw) / 2;
				} else if (a_type == 1) {  // high-pass
					b0 = (1 + cw) / 2, b1 = -(1 + cw), b2 = (1 + cw) / 2;
				} else {  // band-pass, 0 dB peak
					b0 = alpha, b1 = 0, b2 = -alpha;
				}
				a0 = 1 + alpha, a1 = -2 * cw, a2 = 1 - alpha;
				return { b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 };
			}
			float operator()(float x)
			{
				const float y = b0 * x + z1;
				z1 = b1 * x - a1 * y + z2;
				z2 = b2 * x - a2 * y;
				return y;
			}
		};
	}

	std::vector<float> Inhale(std::uint32_t a_sampleRate, float a_seconds, std::uint32_t a_seed)
	{
		// air drawn through a slightly open mouth: broadband noise, rolled off
		// below ~350 Hz and above ~5 kHz, with a soft resonance where the mouth
		// shapes it; it swells and fades, and the resonance drifts a little
		const auto  n = static_cast<std::size_t>(std::max(0.05f, a_seconds) * static_cast<float>(a_sampleRate));
		const float sr = static_cast<float>(a_sampleRate);
		std::vector<float> out(n);
		std::uint32_t      x = a_seed * 747796405u + 2891336453u;
		auto               noise = [&x]() {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            return static_cast<float>(x) / 2147483648.0f - 1.0f;
		};
		auto        hp = Biquad::Make(1, 350.0f, 0.7f, sr);
		auto        lp = Biquad::Make(0, 5200.0f, 0.7f, sr);
		const float f0 = 1100.0f + static_cast<float>(a_seed % 600u);
		auto        bp = Biquad::Make(2, f0, 1.1f, sr);
		double      acc = 0.0;
		for (std::size_t i = 0; i < n; ++i) {
			const float u = static_cast<float>(i) / static_cast<float>(n);
			if (i % 256 == 0) {  // the mouth shape drifts as the breath goes
				bp = [&] { auto q = Biquad::Make(2, f0 * (0.85f + 0.3f * u), 1.1f, sr); q.z1 = bp.z1; q.z2 = bp.z2; return q; }();
			}
			const float w = noise();
			const float shaped = lp(hp(0.55f * w + 1.6f * bp(w)));
			// swell over ~60 %, fade over the rest
			const float env = u < 0.6f ? std::pow(std::sin(1.5707963f * u / 0.6f), 2.0f) :
			                             std::pow(std::cos(1.5707963f * (u - 0.6f) / 0.4f), 2.0f);
			out[i] = shaped * env;
			acc += static_cast<double>(out[i]) * out[i];
		}
		const float rms = static_cast<float>(std::sqrt(acc / static_cast<double>(n)));
		if (rms > 1e-6f) {
			for (auto& v : out) {
				v /= rms;
			}
		}
		return out;
	}

	void HighPass(std::vector<float>& a_buf, std::uint32_t a_sampleRate, float a_cutoff)
	{
		auto f = Biquad::Make(1, std::clamp(a_cutoff, 20.0f, 0.45f * static_cast<float>(a_sampleRate)), 0.7071f, static_cast<float>(a_sampleRate));
		for (auto& v : a_buf) {
			v = f(v);
		}
	}

	void LowPass(std::vector<float>& a_buf, std::uint32_t a_sampleRate, float a_cutoff)
	{
		auto f = Biquad::Make(0, std::min(a_cutoff, 0.45f * static_cast<float>(a_sampleRate)), 0.7071f, static_cast<float>(a_sampleRate));
		for (auto& v : a_buf) {
			v = f(v);
		}
	}

	void Room(std::vector<float>& a_buf, std::uint32_t a_sampleRate, float a_amount)
	{
		// a small, soft room: four damped comb filters into two all-passes
		// (Schroeder/Freeverb style, short delays), a few ms of pre-delay, and the
		// wet level set from the dry signal so the amount means the same for any
		// voice: 0.3 sits about 24 dB under the voice, 1.0 about 14 dB under it
		a_amount = std::clamp(a_amount, 0.0f, 1.0f);
		if (a_amount <= 0.0f || a_buf.empty()) {
			return;
		}
		const float scale = static_cast<float>(a_sampleRate) / 44100.0f;
		const std::size_t tail = static_cast<std::size_t>(0.45f * static_cast<float>(a_sampleRate));
		const std::size_t dryLen = a_buf.size();
		a_buf.resize(dryLen + tail, 0.0f);

		const std::array<int, 4> combLen{ 557, 617, 691, 749 };
		const std::array<int, 2> apLen{ 225, 341 };
		const auto               pre = static_cast<std::size_t>(0.007f * static_cast<float>(a_sampleRate));
		const float              fb = 0.74f, damp = 0.38f;

		std::vector<float> wet(a_buf.size(), 0.0f);
		for (int c = 0; c < 4; ++c) {
			const auto         len = static_cast<std::size_t>(static_cast<float>(combLen[static_cast<std::size_t>(c)]) * scale);
			std::vector<float> line(len, 0.0f);
			float              lp = 0.0f;
			std::size_t        pos = 0;
			for (std::size_t i = 0; i < a_buf.size(); ++i) {
				const float in = i >= pre && i - pre < dryLen ? a_buf[i - pre] : 0.0f;
				const float y = line[pos];
				lp = y * (1.0f - damp) + lp * damp;
				line[pos] = in + lp * fb;
				pos = (pos + 1) % len;
				wet[i] += y;
			}
		}
		for (int a = 0; a < 2; ++a) {
			const auto         len = static_cast<std::size_t>(static_cast<float>(apLen[static_cast<std::size_t>(a)]) * scale);
			std::vector<float> line(len, 0.0f);
			std::size_t        pos = 0;
			for (auto& v : wet) {
				const float b = line[pos];
				line[pos] = v + b * 0.5f;
				v = b - v * 0.5f;
				pos = (pos + 1) % len;
			}
		}
		// a gentle high cut: rooms swallow the top end
		auto lpf = Biquad::Make(0, 4500.0f, 0.7f, static_cast<float>(a_sampleRate));
		double dryE = 0.0, wetE = 0.0;
		for (std::size_t i = 0; i < wet.size(); ++i) {
			wet[i] = lpf(wet[i]);
			wetE += static_cast<double>(wet[i]) * wet[i];
			if (i < dryLen) {
				dryE += static_cast<double>(a_buf[i]) * a_buf[i];
			}
		}
		if (wetE <= 1e-12 || dryE <= 1e-12) {
			a_buf.resize(dryLen);
			return;
		}
		const float wetDb = -24.0f + (a_amount - 0.3f) * (10.0f / 0.7f);
		const float g = std::pow(10.0f, wetDb / 20.0f) * static_cast<float>(std::sqrt(dryE / wetE));
		for (std::size_t i = 0; i < a_buf.size(); ++i) {
			a_buf[i] += wet[i] * g;
		}
		// drop the silent end of the tail
		std::size_t end = a_buf.size();
		while (end > dryLen && std::fabs(a_buf[end - 1]) < 1e-4f) {
			--end;
		}
		a_buf.resize(end);
	}

	void Soften(std::vector<float>& a_buf, float a_amount)
	{
		// raised-cosine in over the first ~30 %, out over the last ~45 %: the
		// middle (where the syllable peaks) is untouched
		const std::size_t n = a_buf.size();
		a_amount = std::clamp(a_amount, 0.0f, 1.0f);
		if (n < 8 || a_amount <= 0.0f) {
			return;
		}
		const auto in = static_cast<std::size_t>(static_cast<float>(n) * 0.30f * a_amount);
		const auto rel = static_cast<std::size_t>(static_cast<float>(n) * 0.45f * a_amount);
		for (std::size_t i = 0; i < in; ++i) {
			a_buf[i] *= 0.5f - 0.5f * std::cos(3.14159265f * static_cast<float>(i) / static_cast<float>(in));
		}
		for (std::size_t i = 0; i < rel; ++i) {
			a_buf[n - 1 - i] *= 0.5f - 0.5f * std::cos(3.14159265f * static_cast<float>(i) / static_cast<float>(rel));
		}
	}

	namespace
	{
		using cpx = std::complex<float>;

		constexpr int kN = 1024;  // ~23 ms at 44.1 kHz
		constexpr int kHop = kN / 4;

		void FFT(std::vector<cpx>& a_data, bool a_inverse)
		{
			const auto n = a_data.size();
			for (std::size_t i = 1, j = 0; i < n; ++i) {  // bit reversal
				std::size_t bit = n >> 1;
				for (; j & bit; bit >>= 1) {
					j ^= bit;
				}
				j ^= bit;
				if (i < j) {
					std::swap(a_data[i], a_data[j]);
				}
			}
			for (std::size_t len = 2; len <= n; len <<= 1) {
				const float ang = 2.0f * std::numbers::pi_v<float> / static_cast<float>(len) * (a_inverse ? 1.0f : -1.0f);
				const cpx   wlen(std::cos(ang), std::sin(ang));
				for (std::size_t i = 0; i < n; i += len) {
					cpx w(1.0f, 0.0f);
					for (std::size_t k = 0; k < len / 2; ++k) {
						const cpx u = a_data[i + k];
						const cpx v = a_data[i + k + len / 2] * w;
						a_data[i + k] = u + v;
						a_data[i + k + len / 2] = u - v;
						w *= wlen;
					}
				}
			}
			if (a_inverse) {
				const float inv = 1.0f / static_cast<float>(n);
				for (auto& x : a_data) {
					x *= inv;
				}
			}
		}

		const std::array<float, kN>& Hann()
		{
			static const auto w = []() {
				std::array<float, kN> out{};
				for (int i = 0; i < kN; ++i) {
					out[i] = 0.5f - 0.5f * std::cos(2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(kN));
				}
				return out;
			}();
			return w;
		}

		float Rms(const std::vector<float>& a_x)
		{
			double acc = 0.0;
			for (float v : a_x) {
				acc += static_cast<double>(v) * v;
			}
			return a_x.empty() ? 0.0f : static_cast<float>(std::sqrt(acc / static_cast<double>(a_x.size())));
		}

		// cubic Hermite sample at fractional position
		float SampleAt(const std::vector<float>& a_x, double a_pos)
		{
			const auto  i = static_cast<std::int64_t>(std::floor(a_pos));
			const float t = static_cast<float>(a_pos - static_cast<double>(i));
			auto        at = [&](std::int64_t k) {
                if (k < 0 || k >= static_cast<std::int64_t>(a_x.size())) {
                    return 0.0f;
                }
                return a_x[static_cast<std::size_t>(k)];
			};
			const float y0 = at(i - 1), y1 = at(i), y2 = at(i + 1), y3 = at(i + 2);
			const float c0 = y1;
			const float c1 = 0.5f * (y2 - y0);
			const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
			const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
			return ((c3 * t + c2) * t + c1) * t + c0;
		}
	}

	void SpectralBlur(std::vector<float>& a_buf, std::uint32_t a_sampleRate, float a_amount)
	{
		a_amount = std::clamp(a_amount, 0.0f, 1.0f);
		if (a_amount <= 0.0f || a_buf.size() < static_cast<std::size_t>(kN)) {
			return;
		}
		const int   half = kN / 2;
		constexpr int hop = kN / 2;  // half-overlap frames: plenty for a blur, half the work
		const float hopSec = static_cast<float>(hop) / static_cast<float>(a_sampleRate);
		// blur widths: time up to ~90 ms (sigma), frequency up to ~2 bins (~85 Hz)
		const float sigT = std::max(0.3f, a_amount * 0.09f / hopSec);
		const float sigF = a_amount * 2.0f;

		std::vector<float> w(kN);
		for (int i = 0; i < kN; ++i) {
			w[static_cast<std::size_t>(i)] = 0.5f - 0.5f * std::cos(2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(kN));
		}
		// padded input
		std::vector<float> x(a_buf.size() + 2 * kN, 0.0f);
		std::copy(a_buf.begin(), a_buf.end(), x.begin() + kN);
		const int frames = static_cast<int>((x.size() - kN) / hop) + 1;

		std::vector<std::vector<float>> power(static_cast<std::size_t>(frames), std::vector<float>(half + 1));
		std::vector<std::vector<float>> phase(static_cast<std::size_t>(frames), std::vector<float>(half + 1));
		std::vector<cpx>                spec(kN);
		for (int f = 0; f < frames; ++f) {
			const std::size_t pos = static_cast<std::size_t>(f) * hop;
			for (int i = 0; i < kN; ++i) {
				spec[static_cast<std::size_t>(i)] = cpx(x[pos + i] * w[static_cast<std::size_t>(i)], 0.0f);
			}
			FFT(spec, false);
			for (int k = 0; k <= half; ++k) {
				power[f][k] = std::norm(spec[static_cast<std::size_t>(k)]);
				phase[f][k] = std::arg(spec[static_cast<std::size_t>(k)]);
			}
		}

		// a Gaussian by three box blurs in a row (running sums): near-identical
		// result, cost independent of the blur width
		auto boxWidths = [](float a_sigma) {
			// widths of 3 boxes whose combined variance matches sigma^2
			const float ideal = std::sqrt(12.0f * a_sigma * a_sigma / 3.0f + 1.0f);
			int         wl = static_cast<int>(std::floor(ideal));
			if (wl % 2 == 0) {
				--wl;
			}
			const int wu = wl + 2;
			const float m = (12.0f * a_sigma * a_sigma - 3.0f * static_cast<float>(wl * wl) - 12.0f * static_cast<float>(wl) - 9.0f) /
			                (-4.0f * static_cast<float>(wl) - 4.0f);
			const int mi = static_cast<int>(std::lround(m));
			std::array<int, 3> w{};
			for (int i = 0; i < 3; ++i) {
				w[static_cast<std::size_t>(i)] = std::max(1, i < mi ? wl : wu);
			}
			return w;
		};
		// box blur of a strided series (edges: average over what exists)
		auto box = [](float* a_data, int a_n, std::ptrdiff_t a_stride, int a_width, std::vector<float>& a_tmp) {
			const int r = a_width / 2;
			if (r <= 0) {
				return;
			}
			a_tmp.resize(static_cast<std::size_t>(a_n));
			double acc = 0.0;
			int    cnt = 0;
			for (int i = 0; i < std::min(r, a_n); ++i) {
				acc += a_data[i * a_stride];
				++cnt;
			}
			for (int i = 0; i < a_n; ++i) {
				if (i + r < a_n) {
					acc += a_data[(i + r) * a_stride];
					++cnt;
				}
				if (i - r - 1 >= 0) {
					acc -= a_data[(i - r - 1) * a_stride];
					--cnt;
				}
				a_tmp[static_cast<std::size_t>(i)] = static_cast<float>(acc / std::max(1, cnt));
			}
			for (int i = 0; i < a_n; ++i) {
				a_data[i * a_stride] = a_tmp[static_cast<std::size_t>(i)];
			}
		};

		// one contiguous frames x bins grid
		const int          bins = half + 1;
		std::vector<float> grid(static_cast<std::size_t>(frames) * static_cast<std::size_t>(bins));
		for (int f = 0; f < frames; ++f) {
			std::copy(power[f].begin(), power[f].end(), grid.begin() + static_cast<std::ptrdiff_t>(f) * bins);
		}
		std::vector<float> tmp;
		for (const int wdt : boxWidths(sigT)) {  // in time, per bin
			for (int k = 0; k < bins; ++k) {
				box(grid.data() + k, frames, bins, wdt, tmp);
			}
		}
		if (sigF > 0.05f) {  // a little in frequency, per frame
			for (const int wdt : boxWidths(sigF)) {
				for (int f = 0; f < frames; ++f) {
					box(grid.data() + static_cast<std::ptrdiff_t>(f) * bins, bins, 1, wdt, tmp);
				}
			}
		}
		std::vector<std::vector<float>> blurred(static_cast<std::size_t>(frames), std::vector<float>(half + 1));
		for (int f = 0; f < frames; ++f) {
			std::copy(grid.begin() + static_cast<std::ptrdiff_t>(f) * bins, grid.begin() + static_cast<std::ptrdiff_t>(f + 1) * bins, blurred[f].begin());
		}

		// rebuild with the original phases, overlap-add
		std::vector<float> y(x.size(), 0.0f), norm(x.size(), 0.0f);
		for (int f = 0; f < frames; ++f) {
			for (int k = 0; k <= half; ++k) {
				// running sums can leave a hair below zero in silence: clamp before the root
				spec[static_cast<std::size_t>(k)] = std::polar(std::sqrt(std::max(0.0f, blurred[f][k])), phase[f][k]);
			}
			for (int k = 1; k < half; ++k) {
				spec[static_cast<std::size_t>(kN - k)] = std::conj(spec[static_cast<std::size_t>(k)]);
			}
			spec[0] = cpx(spec[0].real(), 0.0f);
			spec[static_cast<std::size_t>(half)] = cpx(spec[static_cast<std::size_t>(half)].real(), 0.0f);
			FFT(spec, true);
			const std::size_t pos = static_cast<std::size_t>(f) * hop;
			for (int i = 0; i < kN; ++i) {
				y[pos + i] += spec[static_cast<std::size_t>(i)].real() / static_cast<float>(kN) * w[static_cast<std::size_t>(i)];
				norm[pos + i] += w[static_cast<std::size_t>(i)] * w[static_cast<std::size_t>(i)];
			}
		}
		double before = 0.0, after = 0.0;
		for (std::size_t i = 0; i < a_buf.size(); ++i) {
			const float n = norm[i + kN];
			const float v = n > 1e-3f ? y[i + kN] / n : 0.0f;
			before += static_cast<double>(a_buf[i]) * a_buf[i];
			after += static_cast<double>(v) * v;
			a_buf[i] = v;
		}
		if (after > 1e-12) {  // same loudness as before
			const float g = static_cast<float>(std::sqrt(before / after));
			for (auto& v : a_buf) {
				v *= g;
			}
		}
	}


	std::vector<float> Shape(const std::vector<float>& a_in, std::uint32_t a_sampleRate, const Character& a_c)
	{
		if (a_in.empty() || a_c.Neutral()) {
			return a_in;
		}

		const auto&  w = Hann();
		const float  formant = FormantFactor(a_c.throat);
		const float  breath = std::clamp(a_c.breath, 0.0f, 1.0f);
		// perceptually even slider: noise comes in early, the tone fades late
		const float  noiseAmt = std::pow(breath, 0.5f) * 0.9f;
		const float  toneAmt = 1.0f - 0.85f * std::pow(breath, 1.4f);
		const float  bright = std::clamp(a_c.brightness, -1.0f, 1.0f);
		const float  sr = static_cast<float>(a_sampleRate);
		const int    lifter = std::clamp(static_cast<int>(sr * 0.0012f), 12, kN / 4);  // ~1.2 ms: envelope, not harmonics
		const int    half = kN / 2;

		// padded copy so the first and last frames are complete
		std::vector<float> x(a_in.size() + 2 * kN, 0.0f);
		std::copy(a_in.begin(), a_in.end(), x.begin() + kN);
		std::vector<float> y(x.size(), 0.0f), norm(x.size(), 0.0f);

		// per-bin brightness tilt (natural-log gain) and breath colour, fixed for the clip
		std::vector<float> tilt(half + 1), hiss(half + 1);
		for (int k = 0; k <= half; ++k) {
			const float f = static_cast<float>(k) * sr / static_cast<float>(kN);
			tilt[k] = bright * 0.9f * std::log((f + 300.0f) / 1300.0f);
			// aspiration falls off ~6 dB/oct less than the voiced tone: tilt the noise up
			hiss[k] = std::clamp((f + 150.0f) / 900.0f, 0.2f, 6.0f);
		}

		std::mt19937                          rng(12345u + static_cast<std::uint32_t>(a_in.size()));
		std::uniform_real_distribution<float> phaseDist(0.0f, 2.0f * std::numbers::pi_v<float>);

		std::vector<cpx>   spec(kN), ceps(kN);
		std::vector<float> logMag(half + 1), env(half + 1), phase(half + 1), lin(half + 1), smooth(half + 1);
		const int          smoothW = std::max(2, static_cast<int>(std::lround(250.0f / (sr / static_cast<float>(kN)))));

		for (std::size_t pos = 0; pos + kN <= x.size(); pos += kHop) {
			for (int i = 0; i < kN; ++i) {
				spec[i] = cpx(x[pos + i] * w[i], 0.0f);
			}
			FFT(spec, false);

			for (int k = 0; k <= half; ++k) {
				lin[k] = std::abs(spec[k]);
				logMag[k] = std::log(lin[k] + 1e-7f);
				phase[k] = std::arg(spec[k]);
			}
			// average energy around each bin (~250 Hz either side): the level breath noise has to reach
			if (breath > 0.0f) {
				double acc = 0.0;
				int    count = 0;
				for (int k = 0; k <= std::min(half, smoothW); ++k) {
					acc += static_cast<double>(lin[k]) * lin[k];
					++count;
				}
				for (int k = 0; k <= half; ++k) {
					smooth[k] = static_cast<float>(std::sqrt(std::max(0.0, acc) / std::max(1, count)));
					if (const int add = k + smoothW + 1; add <= half) {
						acc += static_cast<double>(lin[add]) * lin[add];
						++count;
					}
					if (const int drop = k - smoothW; drop >= 0) {
						acc -= static_cast<double>(lin[drop]) * lin[drop];
						--count;
					}
				}
			}

			// spectral envelope by cepstral smoothing
			for (int k = 0; k < kN; ++k) {
				const int m = k <= half ? k : kN - k;
				ceps[k] = cpx(logMag[m], 0.0f);
			}
			FFT(ceps, true);
			for (int q = lifter; q <= kN - lifter; ++q) {
				ceps[q] = 0.0f;
			}
			FFT(ceps, false);
			for (int k = 0; k <= half; ++k) {
				env[k] = ceps[k].real();
			}

			for (int k = 0; k <= half; ++k) {
				// formants move, harmonics (the fine structure) stay where they are
				const float src = static_cast<float>(k) / formant;
				float       newEnv, noiseLevel = 0.0f;
				if (src >= static_cast<float>(half)) {
					newEnv = env[half] - 4.0f;  // nothing above the old top: fade it out
				} else {
					const int   i0 = static_cast<int>(src);
					const int   i1 = std::min(i0 + 1, half);
					const float t = src - static_cast<float>(i0);
					newEnv = env[i0] + (env[i1] - env[i0]) * t;
					noiseLevel = smooth[i0] + (smooth[i1] - smooth[i0]) * t;
				}
				const float fine = logMag[k] - env[k];
				const float harmonic = std::exp(fine + newEnv + tilt[k]) * toneAmt;
				const float noise = breath > 0.0f ? noiseLevel * std::exp(tilt[k]) * noiseAmt * hiss[k] : 0.0f;
				spec[k] = std::polar(harmonic, phase[k]) + std::polar(noise, phaseDist(rng));
			}
			for (int k = 1; k < half; ++k) {
				spec[kN - k] = std::conj(spec[k]);
			}
			spec[0] = cpx(spec[0].real(), 0.0f);
			spec[half] = cpx(spec[half].real(), 0.0f);
			FFT(spec, true);

			for (int i = 0; i < kN; ++i) {
				y[pos + i] += spec[i].real() * w[i];
				norm[pos + i] += w[i] * w[i];
			}
		}

		std::vector<float> out(a_in.size());
		for (std::size_t i = 0; i < out.size(); ++i) {
			const float n = norm[i + kN];
			const float v = n > 1e-4f ? y[i + kN] / n : 0.0f;
			out[i] = std::isfinite(v) ? v : 0.0f;
		}

		// keep the loudness of the original, never clip
		const float inRms = Rms(a_in), outRms = Rms(out);
		float       gain = outRms > 1e-6f ? inRms / outRms : 1.0f;
		float       peak = 0.0f;
		for (float v : out) {
			peak = std::max(peak, std::fabs(v));
		}
		if (peak * gain > 0.98f) {
			gain = 0.98f / peak;
		}
		for (auto& v : out) {
			v *= gain;
		}
		return out;
	}

	std::vector<float> Repitch(const std::vector<float>& a_in, std::uint32_t a_sampleRate, float a_p0, float a_p1,
		float a_trembleDepth, float a_trembleHz)
	{
		if (a_in.empty()) {
			return {};
		}
		a_p0 = std::clamp(a_p0, 0.25f, 4.0f);
		a_p1 = std::clamp(a_p1, 0.25f, 4.0f);
		if (std::fabs(a_p0 - 1.0f) < 1e-4f && std::fabs(a_p1 - 1.0f) < 1e-4f && a_trembleDepth <= 0.0f) {
			return a_in;
		}

		const double avg = 0.5 * (a_p0 + a_p1);
		const auto   outLen = static_cast<std::size_t>(static_cast<double>(a_in.size()) / avg);
		std::vector<float> out;
		out.reserve(outLen + 16);

		const double sr = static_cast<double>(a_sampleRate);
		double       pos = 0.0;
		for (std::size_t j = 0; pos < static_cast<double>(a_in.size() - 1); ++j) {
			const double u = outLen > 0 ? std::min(1.0, static_cast<double>(j) / static_cast<double>(outLen)) : 1.0;
			double       r = a_p0 + (a_p1 - a_p0) * u;
			if (a_trembleDepth > 0.0f) {
				r *= 1.0 + a_trembleDepth * std::sin(2.0 * std::numbers::pi * a_trembleHz * static_cast<double>(j) / sr);
			}
			out.push_back(SampleAt(a_in, pos));
			pos += r;
		}

		// 3 ms fade at the tail so a cut never clicks
		const auto fade = std::min<std::size_t>(out.size(), static_cast<std::size_t>(sr * 0.003));
		for (std::size_t i = 0; i < fade; ++i) {
			out[out.size() - 1 - i] *= static_cast<float>(i) / static_cast<float>(fade);
		}
		return out;
	}

	// ------------------------------------------------------------------ PSOLA

	namespace
	{
		// YIN on a 2x-decimated copy (cheap, plenty for speech pitch)
		struct PitchTrack
		{
			std::vector<float> f0;  // Hz, 0 = unvoiced, one per hop
			std::size_t        hop = 0;  // in input samples
		};

		// breathy voice is still voice: accept fairly aperiodic periods as voiced, or
		// they get treated as noise and scrambled
		constexpr float kYinFirst = 0.2f;
		constexpr float kYinVoiced = 0.45f;

		PitchTrack TrackPitch(const std::vector<float>& a_x, std::uint32_t a_sr)
		{
			PitchTrack t;
			const int dec = a_sr > 30000 ? 2 : 1;
			const float sr = static_cast<float>(a_sr) / static_cast<float>(dec);
			// decimate with a short low-pass
			std::vector<float> y(a_x.size() / static_cast<std::size_t>(dec));
			for (std::size_t i = 0; i < y.size(); ++i) {
				const std::size_t j = i * static_cast<std::size_t>(dec);
				const float a = a_x[j];
				const float b = j + 1 < a_x.size() ? a_x[j + 1] : a;
				const float c = j > 0 ? a_x[j - 1] : a;
				y[i] = dec == 2 ? 0.5f * a + 0.25f * (b + c) : a;
			}
			const int W = static_cast<int>(sr * 0.0232f);           // ~23 ms window
			const int tauMin = static_cast<int>(sr / 600.0f);
			const int tauMax = static_cast<int>(sr / 60.0f);
			const int hop = std::max(1, static_cast<int>(sr * 0.005f));
			t.hop = static_cast<std::size_t>(hop * dec);
			const int seg = W + tauMax;
			int nfft = 1;
			while (nfft < seg + W) {
				nfft <<= 1;
			}
			// frame energies for a gate
			const int frames = static_cast<int>(y.size()) > seg ? (static_cast<int>(y.size()) - seg) / hop + 1 : 0;
			t.f0.assign(static_cast<std::size_t>(std::max(0, frames)), 0.0f);
			if (frames <= 0) {
				return t;
			}
			std::vector<float> energy(static_cast<std::size_t>(frames));
			float emax = 0.0f;
			for (int f = 0; f < frames; ++f) {
				double e = 0.0;
				for (int j = 0; j < W; ++j) {
					e += static_cast<double>(y[f * hop + j]) * y[f * hop + j];
				}
				energy[static_cast<std::size_t>(f)] = static_cast<float>(e / W);
				emax = std::max(emax, energy[static_cast<std::size_t>(f)]);
			}
			std::vector<cpx> A(static_cast<std::size_t>(nfft)), B(static_cast<std::size_t>(nfft));
			std::vector<double> cs(static_cast<std::size_t>(seg) + 1);
			std::vector<float> d(static_cast<std::size_t>(tauMax) + 1), cm(static_cast<std::size_t>(tauMax) + 1);
			for (int f = 0; f < frames; ++f) {
				if (energy[static_cast<std::size_t>(f)] < emax * 1e-4f) {  // -40 dB: silence
					continue;
				}
				const float* x = y.data() + f * hop;
				std::fill(A.begin(), A.end(), cpx{});
				std::fill(B.begin(), B.end(), cpx{});
				for (int j = 0; j < seg; ++j) {
					A[static_cast<std::size_t>(j)] = x[j];
				}
				for (int j = 0; j < W; ++j) {
					B[static_cast<std::size_t>(j)] = x[j];
				}
				FFT(A, false);
				FFT(B, false);
				for (int k = 0; k < nfft; ++k) {
					A[static_cast<std::size_t>(k)] *= std::conj(B[static_cast<std::size_t>(k)]);
				}
				FFT(A, true);  // A[tau] = sum_j x[j] x[j+tau]  (j < W)
				cs[0] = 0.0;
				for (int j = 0; j < seg; ++j) {
					cs[static_cast<std::size_t>(j) + 1] = cs[static_cast<std::size_t>(j)] + static_cast<double>(x[j]) * x[j];
				}
				const double e0 = cs[static_cast<std::size_t>(W)];
				double run = 0.0;
				cm[0] = 1.0f;
				for (int tau = 1; tau <= tauMax; ++tau) {
					const double et = cs[static_cast<std::size_t>(tau + W)] - cs[static_cast<std::size_t>(tau)];
					const double dv = std::max(0.0, e0 + et - 2.0 * A[static_cast<std::size_t>(tau)].real());
					d[static_cast<std::size_t>(tau)] = static_cast<float>(dv);
					run += dv;
					cm[static_cast<std::size_t>(tau)] = run > 0.0 ? static_cast<float>(dv * tau / run) : 1.0f;
				}
				int best = -1;
				for (int tau = tauMin; tau < tauMax; ++tau) {
					if (cm[static_cast<std::size_t>(tau)] < kYinFirst) {
						while (tau + 1 < tauMax && cm[static_cast<std::size_t>(tau) + 1] < cm[static_cast<std::size_t>(tau)]) {
							++tau;
						}
						best = tau;
						break;
					}
				}
				if (best < 0) {
					int arg = tauMin;
					for (int tau = tauMin; tau < tauMax; ++tau) {
						if (cm[static_cast<std::size_t>(tau)] < cm[static_cast<std::size_t>(arg)]) {
							arg = tau;
						}
					}
					if (cm[static_cast<std::size_t>(arg)] < kYinVoiced) {
						best = arg;
					}
				}
				if (best < 0) {
					continue;
				}
				float tau = static_cast<float>(best);
				if (best > tauMin && best < tauMax - 1) {
					const float a = cm[static_cast<std::size_t>(best) - 1], b = cm[static_cast<std::size_t>(best)], c = cm[static_cast<std::size_t>(best) + 1];
					const float den = a - 2.0f * b + c;
					if (std::fabs(den) > 1e-9f) {
						tau += 0.5f * (a - c) / den;
					}
				}
				t.f0[static_cast<std::size_t>(f)] = sr / tau;
			}
			// clean up: drop isolated voiced frames, fix octave slips against the median
			auto& f0 = t.f0;
			std::vector<float> v;
			for (float h : f0) {
				if (h > 0.0f) {
					v.push_back(h);
				}
			}
			if (v.size() >= 3) {
				std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
				const float med = v[v.size() / 2];
				for (auto& h : f0) {
					if (h <= 0.0f) {
						continue;
					}
					if (h > med * 1.7f) {
						h *= 0.5f;
					} else if (h < med * 0.59f) {
						h *= 2.0f;
					}
				}
			}
			for (std::size_t i = 0; i < f0.size(); ++i) {
				const bool l = i > 0 && f0[i - 1] > 0.0f;
				const bool r = i + 1 < f0.size() && f0[i + 1] > 0.0f;
				if (f0[i] > 0.0f && !l && !r) {
					f0[i] = 0.0f;
				}
			}
			return t;
		}
	}

	PitchMarks AnalyzePitch(const std::vector<float>& a_in, std::uint32_t a_sampleRate)
	{
		PitchMarks m;
		m.length = a_in.size();
		const auto n = static_cast<std::int64_t>(a_in.size());
		if (n < 64) {
			return m;
		}
		const auto track = TrackPitch(a_in, a_sampleRate);
		const auto hop = static_cast<std::int64_t>(std::max<std::size_t>(1, track.hop));
		const float sr = static_cast<float>(a_sampleRate);
		// the analysis window is centred ~12 ms after a frame's start
		const auto centre = static_cast<std::int64_t>(sr * 0.0116f);
		auto f0At = [&](std::int64_t a_pos) {
			if (track.f0.empty()) {
				return 0.0f;
			}
			const auto i = std::clamp<std::int64_t>((a_pos - centre + hop / 2) / hop, 0, static_cast<std::int64_t>(track.f0.size()) - 1);
			return track.f0[static_cast<std::size_t>(i)];
		};

		// low-passed copy for finding the main peak of each period
		std::vector<float> lp(a_in.size());
		{
			const float a = std::exp(-6.2831853f * 900.0f / sr);
			float s1 = 0.0f, s2 = 0.0f;
			for (std::size_t i = 0; i < a_in.size(); ++i) {
				s1 = a * s1 + (1.0f - a) * a_in[i];
				s2 = a * s2 + (1.0f - a) * s1;
				lp[i] = s2;
			}
			// undo the 2-pole group delay roughly (~ 1/(2*pi*900) * 2 s)
			const auto shift = static_cast<std::size_t>(sr * 2.0f / (6.2831853f * 900.0f));
			if (shift > 0 && shift < lp.size()) {
				std::rotate(lp.begin(), lp.begin() + static_cast<std::ptrdiff_t>(shift), lp.end());
				std::fill(lp.end() - static_cast<std::ptrdiff_t>(shift), lp.end(), 0.0f);
			}
		}

		// voiced runs from the track, in samples
		struct Run
		{
			std::int64_t a, b;
		};
		std::vector<Run> runs;
		for (std::size_t i = 0; i < track.f0.size();) {
			if (track.f0[i] <= 0.0f) {
				++i;
				continue;
			}
			std::size_t j = i;
			while (j < track.f0.size() && track.f0[j] > 0.0f) {
				++j;
			}
			const std::int64_t a = std::max<std::int64_t>(0, static_cast<std::int64_t>(i) * hop + centre - hop / 2);
			const std::int64_t b = std::min<std::int64_t>(n, static_cast<std::int64_t>(j) * hop + centre + hop / 2);
			if (b - a > static_cast<std::int64_t>(sr * 0.02f)) {
				runs.push_back({ a, b });
			}
			i = j;
		}

		std::vector<std::pair<std::int64_t, float>> voicedMarks;  // pos, period
		for (const auto& r : runs) {
			// anchor: the strongest peak of the run
			std::int64_t anchor = r.a;
			float best = 0.0f;
			for (std::int64_t i = r.a; i < r.b; ++i) {
				if (lp[static_cast<std::size_t>(i)] > best) {
					best = lp[static_cast<std::size_t>(i)];
					anchor = i;
				}
			}
			std::vector<std::pair<std::int64_t, float>> marks{ { anchor, 0.0f } };
			for (int dir : { 1, -1 }) {
				std::int64_t cur = anchor;
				for (int guard = 0; guard < 4000; ++guard) {
					float f = f0At(cur);
					if (f <= 0.0f) {
						f = f0At(cur + dir * hop);
					}
					if (f <= 0.0f) {
						break;
					}
					const float T = sr / f;
					const auto lo = cur + dir * static_cast<std::int64_t>(0.8f * T);
					const auto hi = cur + dir * static_cast<std::int64_t>(1.2f * T);
					const auto from = std::min(lo, hi), to = std::max(lo, hi);
					if (from < r.a || to >= r.b) {
						break;
					}
					std::int64_t pk = cur + dir * static_cast<std::int64_t>(T);
					float pv = -1e9f;
					for (std::int64_t i = from; i <= to; ++i) {
						// prefer the peak near the expected spot
						const float w = 1.0f - 0.3f * std::fabs(static_cast<float>(i - (cur + dir * static_cast<std::int64_t>(T)))) / (0.2f * T);
						const float v = lp[static_cast<std::size_t>(i)] * w;
						if (v > pv) {
							pv = v;
							pk = i;
						}
					}
					cur = pk;
					marks.push_back({ cur, 0.0f });
				}
			}
			std::ranges::sort(marks, {}, &std::pair<std::int64_t, float>::first);
			for (std::size_t i = 0; i < marks.size(); ++i) {
				float p;
				if (marks.size() == 1) {
					const float f = f0At(marks[i].first);
					p = f > 0.0f ? sr / f : sr * 0.005f;
				} else if (i == 0) {
					p = static_cast<float>(marks[1].first - marks[0].first);
				} else if (i + 1 == marks.size()) {
					p = static_cast<float>(marks[i].first - marks[i - 1].first);
				} else {
					p = 0.5f * static_cast<float>(marks[i + 1].first - marks[i - 1].first);
				}
				voicedMarks.push_back({ marks[i].first, std::clamp(p, sr / 600.0f, sr / 60.0f) });
			}
		}
		std::ranges::sort(voicedMarks, {}, &std::pair<std::int64_t, float>::first);

		// assemble: unvoiced 5 ms marks in between the voiced runs
		const float uhop = sr * 0.005f;
		std::size_t vi = 0;
		std::int64_t pos = 0;
		while (pos < n || vi < voicedMarks.size()) {
			// keep laying unvoiced marks right up to the voiced run, so the hand-over
			// overlaps (jumping ahead early left a hole that mangled attacks)
			if (vi < voicedMarks.size() && voicedMarks[vi].first <= pos) {
				// take the voiced run
				while (vi < voicedMarks.size()) {
					const auto [p, per] = voicedMarks[vi];
					if (!m.pos.empty() && p <= m.pos.back()) {
						++vi;
						continue;
					}
					m.pos.push_back(static_cast<std::int32_t>(p));
					m.period.push_back(per);
					m.voiced.push_back(1);
					++m.voicedCount;
					++vi;
					// a gap bigger than ~1.6 periods ends the run
					if (vi < voicedMarks.size() && voicedMarks[vi].first - p > static_cast<std::int64_t>(1.6f * per)) {
						break;
					}
				}
				pos = m.pos.back() + static_cast<std::int64_t>(m.period.back());
				continue;
			}
			if (pos >= n) {
				break;
			}
			m.pos.push_back(static_cast<std::int32_t>(pos));
			m.period.push_back(uhop);
			m.voiced.push_back(0);
			pos += static_cast<std::int64_t>(uhop);
		}
		return m;
	}

	namespace
	{
		// gentle high shelf from ~2 kHz up (slope 1), a_db can be small
		void HighShelf(std::vector<float>& a_buf, float a_sr, float a_db)
		{
			if (std::fabs(a_db) < 0.01f) {
				return;
			}
			const float A = std::pow(10.0f, a_db / 40.0f);
			const float w0 = 6.2831853f * 2000.0f / a_sr, cw = std::cos(w0), sw = std::sin(w0);
			const float alpha = sw / 2.0f * std::sqrt(2.0f);
			const float sa = 2.0f * std::sqrt(A) * alpha;
			const float b0 = A * ((A + 1) + (A - 1) * cw + sa), b1 = -2 * A * ((A - 1) + (A + 1) * cw), b2 = A * ((A + 1) + (A - 1) * cw - sa);
			const float a0 = (A + 1) - (A - 1) * cw + sa, a1 = 2 * ((A - 1) - (A + 1) * cw), a2 = (A + 1) - (A - 1) * cw - sa;
			float       z1 = 0.0f, z2 = 0.0f;
			for (auto& v : a_buf) {
				const float y = (b0 / a0) * v + z1;
				z1 = (b1 / a0) * v - (a1 / a0) * y + z2;
				z2 = (b2 / a0) * v - (a2 / a0) * y;
				v = y;
			}
		}
	}

	std::vector<float> PitchTime(const std::vector<float>& a_in, std::uint32_t a_sampleRate, const PitchMarks& a_m,
		float a_p0, float a_p1, float a_stretch, float a_trembleDepth, float a_trembleHz)
	{
		const std::size_t n = a_in.size();
		if (n == 0 || a_m.pos.empty() || a_m.length != n) {
			// no analysis: the old path
			auto s = a_stretch > 1.001f ? Stretch(a_in, a_sampleRate, a_stretch) : a_in;
			return Repitch(s, a_sampleRate, a_p0, a_p1, a_trembleDepth, a_trembleHz);
		}
		a_p0 = std::clamp(a_p0, 0.55f, 1.9f);
		a_p1 = std::clamp(a_p1, 0.55f, 1.9f);
		a_stretch = std::clamp(a_stretch, 0.5f, 3.0f);
		if (a_stretch > 1.001f) {
			// pitch first, with PSOLA mapping one period to one period (nothing repeated),
			// then length with WSOLA, which repeats longer best-matching chunks: repeating
			// single periods in PSOLA's irregular pattern adds a sub-harmonic buzz
			auto pitched = PitchTime(a_in, a_sampleRate, a_m, a_p0, a_p1, 1.0f, a_trembleDepth, a_trembleHz);
			auto out = Stretch(pitched, a_sampleRate, a_stretch);
			// WSOLA's chunk joins dull the top end a little (measured ~0.6 dB at 1.15x,
			// ~0.9 dB at 1.7x): put it back
			HighShelf(out, static_cast<float>(a_sampleRate), 0.5f + 0.6f * (a_stretch - 1.0f));
			return out;
		}
		const double avg = 0.5 * (a_p0 + a_p1);
		const auto outLen = static_cast<std::size_t>(static_cast<double>(n) * a_stretch / avg);
		if (outLen < 16) {
			return {};
		}
		const double warp = static_cast<double>(n) / static_cast<double>(outLen);  // output -> input time
		const float sr = static_cast<float>(a_sampleRate);
		const int maxHalf = static_cast<int>(sr / 60.0f) + 2;
		std::vector<float> out(outLen + 2 * static_cast<std::size_t>(maxHalf), 0.0f);

		const auto& P = a_m.pos;
		double s = static_cast<double>(P.front()) / warp;  // first synthesis mark
		if (s > static_cast<double>(outLen)) {
			s = 0.0;
		}
		bool prevVoiced = false;
		bool firstGrain = true;  // nothing before it to overlap: its leading half stays flat
		double prevS = -1.0;     // output position of the previous grain
		bool   prevWasVoiced = false;
		// the read position advances by the *local* pitch ratio, like resampling does,
		// so every step consumes exactly one period even inside a glide (a straight
		// line would skip periods early in a rising glide and repeat them late)
		double aPos = static_cast<double>(P.front());
		while (s < static_cast<double>(outLen)) {
			const double u = s / static_cast<double>(outLen);
			double r = a_p0 + (a_p1 - a_p0) * u;
			if (a_trembleDepth > 0.0f) {
				r *= 1.0 + a_trembleDepth * std::sin(2.0 * std::numbers::pi * a_trembleHz * s / sr);
			}
			const double a = aPos;
			// nearest analysis mark
			auto it = std::lower_bound(P.begin(), P.end(), static_cast<std::int32_t>(a));
			std::size_t i = static_cast<std::size_t>(it - P.begin());
			if (i >= P.size()) {
				i = P.size() - 1;
			} else if (i > 0 && (a - P[i - 1]) < (P[i] - a)) {
				--i;
			}
			const bool voiced = a_m.voiced[i] != 0;
			const float per = a_m.period[i];
			if (voiced && !prevVoiced) {
				// entering a voiced run: put the synthesis grid on this mark's mapped
				// time, so the run starts in phase (otherwise it inherits the arbitrary
				// phase of the unvoiced grid, shifts the voice and doubles/skips periods)
				const double delta = static_cast<double>(P[i]) - aPos;
				if (std::fabs(delta) <= static_cast<double>(per)) {
					aPos = static_cast<double>(P[i]);
					s += delta / r;
				}
			}
			prevVoiced = voiced;
			// step by the real distance to the next mark (not an averaged period), so an
			// unchanged pass maps grains one-to-one and nothing gets doubled or skipped
			float gap = per;
			if (voiced && i + 1 < P.size() && a_m.voiced[i + 1]) {
				gap = static_cast<float>(P[i + 1] - P[i]);
			} else if (voiced && i > 0 && a_m.voiced[i - 1]) {
				gap = static_cast<float>(P[i] - P[i - 1]);
			}
			double step = voiced ? gap / r : per;
			step = std::max(step, 4.0);

			// Grain shape. Voiced: exactly one output period around its pitch pulse,
			// full strength in the middle, with short crossfades (~1/4 period) half-way
			// to the neighbouring pulses, where the waveform is quietest. Neighbouring
			// crossfades are complementary, so an unchanged pass reconstructs exactly,
			// and when the pitch moves, any misalignment only touches those short quiet
			// joins (the classic 2-period Hann overlap cancels upper harmonics over a
			// whole period whenever the pitch is moved even slightly).
			// Unvoiced: plain Hann halves, 5 ms.
			double leftC, leftX, rightC, rightX;
			const bool   nextVoiced = voiced && i + 1 < P.size() && a_m.voiced[i + 1];
			const double prevStep = prevS >= 0.0 ? s - prevS : 0.0;  // real output distance to the previous grain
			if (voiced) {
				const double xf = std::clamp(0.25 * std::min(step, prevStep > 0.0 ? prevStep : step), 12.0, 0.5 * step);
				if (prevWasVoiced && prevStep > 0.0) {
					leftC = -0.5 * prevStep;
					leftX = std::clamp(0.25 * std::min(step, prevStep), 12.0, 0.5 * prevStep);
				} else {
					const double hl = prevStep > 0.0 ? prevStep : static_cast<double>(per);
					leftC = -0.5 * hl;
					leftX = hl;
				}
				if (nextVoiced) {
					rightC = 0.5 * step;
					rightX = xf;
				} else {
					rightC = 0.5 * step;
					rightX = step;
				}
			} else {
				const double hl = prevStep > 0.0 ? prevStep : static_cast<double>(per);
				leftC = -0.5 * hl;
				leftX = hl;
				rightC = 0.5 * static_cast<double>(per);
				rightX = static_cast<double>(per);
			}
			const int kLo = std::max(-(maxHalf - 1), static_cast<int>(std::floor(leftC - 0.5 * leftX)));
			const int kHi = std::min(maxHalf - 1, static_cast<int>(std::ceil(rightC + 0.5 * rightX)));
			auto ramp = [](double a_t, double a_c, double a_x) {  // 0 -> 1 raised cosine centred at a_c, a_x wide
				if (a_x <= 0.0) {
					return a_t >= a_c ? 1.0 : 0.0;
				}
				const double u = (a_t - a_c) / a_x + 0.5;
				if (u <= 0.0) {
					return 0.0;
				}
				if (u >= 1.0) {
					return 1.0;
				}
				return 0.5 - 0.5 * std::cos(3.14159265358979 * u);
			};

			std::int64_t centreIn = P[i];
			if (!voiced) {
				// unvoiced (breath, consonants, and the faint edges of voice the tracker
				// leaves out): read from the exact mapped time, so it comes through intact.
				// Stretching is done by WSOLA afterwards, so nothing here is repeated
				centreIn = static_cast<std::int64_t>(std::llround(a));
			}
			const auto centreOut = static_cast<std::int64_t>(std::llround(s)) + maxHalf;

			for (int k = kLo; k <= kHi; ++k) {
				const std::int64_t si = centreIn + k;
				if (si < 0 || si >= static_cast<std::int64_t>(n)) {
					continue;
				}
				const double t = static_cast<double>(k);
				const double up = firstGrain ? 1.0 : ramp(t, leftC, leftX);  // the first grain has nothing before it
				const float  w = static_cast<float>(up * (1.0 - ramp(t, rightC, rightX)));
				const std::int64_t o = centreOut + k;
				if (o >= 0 && o < static_cast<std::int64_t>(out.size())) {
					out[static_cast<std::size_t>(o)] += a_in[static_cast<std::size_t>(si)] * w;
				}
			}
			prevS = s;
			prevWasVoiced = voiced;
			firstGrain = false;
			s += step;
			aPos += step * r;
		}
		std::vector<float> res(out.begin() + maxHalf, out.begin() + maxHalf + static_cast<std::ptrdiff_t>(outLen));
		// the part before the first mark (usually silence or a breathy onset): warped copy
		const auto firstOut = static_cast<std::size_t>(static_cast<double>(P.front()) / warp);
		for (std::size_t j = 0; j < firstOut && j < res.size(); ++j) {
			const float w = firstOut > 0 ? static_cast<float>(j) / static_cast<float>(firstOut) : 1.0f;
			res[j] = res[j] * w + SampleAt(a_in, static_cast<double>(j) * warp) * (1.0f - w);
		}
		// re-spaced grains meet a little out of step at their joins, which dulls the
		// top end slightly once the pitch moves (measured ~0.25 dB, roughly flat from
		// a quarter semitone on); a gentle high shelf puts it back
		HighShelf(res, sr, static_cast<float>(0.25 * std::min(1.0, std::fabs(std::log(avg)) / 0.03)));
		const auto fade = std::min<std::size_t>(res.size(), static_cast<std::size_t>(sr * 0.003f));
		for (std::size_t j = 0; j < fade; ++j) {
			res[res.size() - 1 - j] *= static_cast<float>(j) / static_cast<float>(fade);
		}
		return res;
	}

	float MedianF0(const PitchMarks& a_m, std::uint32_t a_sampleRate)
	{
		std::vector<float> f;
		for (std::size_t i = 0; i < a_m.pos.size(); ++i) {
			if (a_m.voiced[i] && a_m.period[i] > 0.0f) {
				f.push_back(static_cast<float>(a_sampleRate) / a_m.period[i]);
			}
		}
		if (f.size() < 3) {
			return 0.0f;
		}
		std::nth_element(f.begin(), f.begin() + static_cast<std::ptrdiff_t>(f.size() / 2), f.end());
		return f[f.size() / 2];
	}

	std::vector<float> PitchTimeCurve(const std::vector<float>& a_in, std::uint32_t a_sampleRate, const PitchMarks& a_m,
		float a_pAvg, float a_stretch, const std::vector<float>& a_targetHz, float a_hop, float a_medianHz, float a_keep)
	{
		const std::size_t n = a_in.size();
		a_pAvg = std::clamp(a_pAvg, 0.55f, 1.9f);
		a_stretch = std::clamp(a_stretch, 0.5f, 3.0f);
		if (n == 0 || a_m.pos.empty() || a_m.length != n || a_m.voicedCount < 3 || a_targetHz.empty() || a_medianHz <= 0.0f ||
			a_hop <= 0.0f) {
			return PitchTime(a_in, a_sampleRate, a_m, a_pAvg, a_pAvg, a_stretch);
		}
		const float  sr = static_cast<float>(a_sampleRate);
		const double warp = a_pAvg;  // output -> input time, before the stretch (same contract as PitchTime)
		const auto   outLen = static_cast<std::size_t>(static_cast<double>(n) / warp);
		if (outLen < 16) {
			return {};
		}
		const int          maxHalf = static_cast<int>(sr / 50.0f) + 2;
		std::vector<float> out(outLen + 2 * static_cast<std::size_t>(maxHalf), 0.0f);
		const auto&        P = a_m.pos;

		auto targetAt = [&](double a_outSample) {  // Hz at this point of the pitched (pre-stretch) output
			const double t = a_outSample / sr * a_stretch / a_hop;
			const double c = std::clamp(t, 0.0, static_cast<double>(a_targetHz.size() - 1));
			const auto   i = static_cast<std::size_t>(c);
			const double f = c - static_cast<double>(i);
			const float  a = a_targetHz[i], b = a_targetHz[std::min(i + 1, a_targetHz.size() - 1)];
			return static_cast<float>(a + (b - a) * f);
		};
		auto ramp = [](double a_t, double a_c, double a_x) {  // 0 -> 1 raised cosine centred at a_c, a_x wide
			if (a_x <= 0.0) {
				return a_t >= a_c ? 1.0 : 0.0;
			}
			const double u = (a_t - a_c) / a_x + 0.5;
			return u <= 0.0 ? 0.0 : u >= 1.0 ? 1.0 : 0.5 - 0.5 * std::cos(3.14159265358979 * u);
		};

		// Classic TD-PSOLA with a linear time map: the grain for output position s is
		// the pitch period nearest to input position s * warp, and grains are laid
		// target-period apart. Each boundary between two grains gets one crossfade
		// (centre half-way, width a quarter of the spacing for voice, the full spacing
		// for noise), shared by both grains, so the weights always sum to one.
		double s = static_cast<double>(P.front()) / warp;
		double prevS = -1.0, prevX = 0.0;
		bool   first = true;
		while (s < static_cast<double>(outLen)) {
			const double a = s * warp;
			auto         it = std::lower_bound(P.begin(), P.end(), static_cast<std::int32_t>(a));
			std::size_t  i = static_cast<std::size_t>(it - P.begin());
			if (i >= P.size()) {
				i = P.size() - 1;
			} else if (i > 0 && (a - P[i - 1]) < (P[i] - a)) {
				--i;
			}
			const bool  voiced = a_m.voiced[i] != 0;
			const float per = a_m.period[i];
			double      step;
			if (voiced) {
				const float src = sr / per;
				const float target = targetAt(s);
				// keep a share of the syllable's own movement around its median
				float want = target * std::pow(src / a_medianHz, a_keep);
				float r = std::clamp(want / src, 0.6f, 1.7f);
				step = std::max(static_cast<double>(per) / r, 16.0);
			} else {
				step = per;
			}
			const double X = voiced ? std::clamp(0.25 * step, 12.0, 0.5 * step) : step;
			const double leftC = prevS >= 0.0 ? -0.5 * (s - prevS) : -0.5 * step;
			const double leftX = prevS >= 0.0 ? prevX : step;
			const double rightC = 0.5 * step, rightX = X;
			const std::int64_t centreIn = voiced ? P[i] : static_cast<std::int64_t>(std::llround(a));
			const auto         centreOut = static_cast<std::int64_t>(std::llround(s)) + maxHalf;
			const int kLo = std::max(-(maxHalf - 1), static_cast<int>(std::floor(leftC - 0.5 * leftX)));
			const int kHi = std::min(maxHalf - 1, static_cast<int>(std::ceil(rightC + 0.5 * rightX)));
			for (int k = kLo; k <= kHi; ++k) {
				const std::int64_t si = centreIn + k;
				if (si < 0 || si >= static_cast<std::int64_t>(n)) {
					continue;
				}
				const double t = static_cast<double>(k);
				const double up = first ? 1.0 : ramp(t, leftC, leftX);
				const float  w = static_cast<float>(up * (1.0 - ramp(t, rightC, rightX)));
				const std::int64_t o = centreOut + k;
				if (o >= 0 && o < static_cast<std::int64_t>(out.size())) {
					out[static_cast<std::size_t>(o)] += a_in[static_cast<std::size_t>(si)] * w;
				}
			}
			prevS = s;
			prevX = X;
			first = false;
			s += step;
		}
		std::vector<float> res(out.begin() + maxHalf, out.begin() + maxHalf + static_cast<std::ptrdiff_t>(outLen));
		const auto firstOut = static_cast<std::size_t>(static_cast<double>(P.front()) / warp);
		for (std::size_t j = 0; j < firstOut && j < res.size(); ++j) {
			const float w = firstOut > 0 ? static_cast<float>(j) / static_cast<float>(firstOut) : 1.0f;
			res[j] = res[j] * w + SampleAt(a_in, static_cast<double>(j) * warp) * (1.0f - w);
		}
		HighShelf(res, sr, 0.25f);
		const auto fade = std::min<std::size_t>(res.size(), static_cast<std::size_t>(sr * 0.003f));
		for (std::size_t j = 0; j < fade; ++j) {
			res[res.size() - 1 - j] *= static_cast<float>(j) / static_cast<float>(fade);
		}
		if (a_stretch > 1.001f) {
			auto st = Stretch(res, a_sampleRate, a_stretch);
			HighShelf(st, sr, 0.5f + 0.6f * (a_stretch - 1.0f));
			return st;
		}
		return res;
	}

	void SmoothColour(std::vector<float>& a_x, std::uint32_t a_sampleRate, float a_amount, float a_seconds)
	{
		a_amount = std::clamp(a_amount, 0.0f, 1.0f);
		const int half = kN / 2;
		if (a_amount <= 0.0f || a_x.size() < static_cast<std::size_t>(kN)) {
			return;
		}
		const auto&        w = Hann();
		const float        sr = static_cast<float>(a_sampleRate);
		std::vector<float> xs(a_x.size() + 2 * kN, 0.0f);
		std::copy(a_x.begin(), a_x.end(), xs.begin() + kN);
		constexpr int hop = kN / 2;  // the colour moves slowly: half-overlap frames are enough
		const std::size_t frames = (xs.size() - kN) / hop + 1;
		const float       binHz = sr / kN;
		int               kLo = 0, kHi = half;
		while (kLo < half && static_cast<float>(kLo) * binHz < 100.0f) {
			++kLo;
		}
		while (kHi > 0 && static_cast<float>(kHi) * binHz > 5000.0f) {
			--kHi;
		}

		// analysis: spectrum, envelope and energy of every frame
		std::vector<cpx>   spec(kN);
		std::vector<float> logm(half + 1), tmp(half + 1);
		constexpr int      kBox = 5;
		std::vector<cpx>   spectra(frames * (half + 1));
		std::vector<float> envs(frames * (half + 1));
		std::vector<float> energy(frames, 0.0f);
		for (std::size_t f = 0; f < frames; ++f) {
			const std::size_t pos = f * hop;
			for (int i = 0; i < kN; ++i) {
				spec[i] = cpx(xs[pos + i] * w[i], 0.0f);
			}
			FFT(spec, false);
			double e = 0.0;
			for (int k = 0; k <= half; ++k) {
				spectra[f * (half + 1) + k] = spec[k];
				const float m = std::norm(spec[k]);
				e += m;
				logm[k] = 0.5f * std::log(m + 1e-12f);
			}
			energy[f] = static_cast<float>(e);
			// envelope: the log spectrum smoothed across frequency (two box passes =
			// a triangle ~+-10 bins, ~+-430 Hz), which irons out the harmonics like a
			// cepstral lifter does, without two extra FFTs per frame
			for (int pass = 0; pass < 2; ++pass) {
				const auto& src = pass == 0 ? logm : tmp;
				auto&       dst = pass == 0 ? tmp : logm;
				double      acc = 0.0;
				int         cnt = 0;
				for (int k = 0; k <= std::min(half, kBox); ++k) {
					acc += src[k];
					++cnt;
				}
				for (int k = 0; k <= half; ++k) {
					dst[k] = static_cast<float>(acc / cnt);
					if (const int add = k + kBox + 1; add <= half) {
						acc += src[add];
						++cnt;
					}
					if (const int drop = k - kBox; drop >= 0) {
						acc -= src[drop];
						--cnt;
					}
				}
			}
			std::copy(logm.begin(), logm.end(), envs.begin() + static_cast<std::ptrdiff_t>(f * (half + 1)));
		}
		const float maxE = *std::max_element(energy.begin(), energy.end());
		if (maxE <= 0.0f) {
			return;
		}
		const float gate = maxE * 1e-4f;  // -40 dB: silence and pauses are left alone

		// loudness-weighted moving average of the envelope (Hann over +-W frames)
		const int          W = std::max(1, static_cast<int>(0.5f * a_seconds * sr / hop));
		std::vector<float> tw(2 * W + 1);
		for (int d = -W; d <= W; ++d) {
			tw[static_cast<std::size_t>(d + W)] = 0.5f + 0.5f * std::cos(3.14159265f * static_cast<float>(d) / static_cast<float>(W + 1));
		}
		std::vector<float> y(xs.size(), 0.0f), nrm(xs.size(), 0.0f), target(half + 1);
		for (std::size_t f = 0; f < frames; ++f) {
			const std::size_t pos = f * hop;
			for (int k = 0; k <= half; ++k) {
				spec[k] = spectra[f * (half + 1) + k];
			}
			if (energy[f] > gate) {
				std::fill(target.begin(), target.end(), 0.0f);
				double wsum = 0.0;
				for (int d = -W; d <= W; ++d) {
					const auto g = static_cast<std::ptrdiff_t>(f) + d;
					if (g < 0 || g >= static_cast<std::ptrdiff_t>(frames) || energy[static_cast<std::size_t>(g)] <= gate) {
						continue;
					}
					// sqrt of energy: loud frames lead, quiet ones still count a little
					const double wt = tw[static_cast<std::size_t>(d + W)] * std::sqrt(static_cast<double>(energy[static_cast<std::size_t>(g)]));
					for (int k = 0; k <= half; ++k) {
						target[k] += static_cast<float>(wt) * envs[static_cast<std::size_t>(g) * (half + 1) + k];
					}
					wsum += wt;
				}
				if (wsum > 0.0) {
					double mean = 0.0;
					for (int k = 0; k <= half; ++k) {
						target[k] = static_cast<float>(target[k] / wsum) - envs[f * (half + 1) + k];  // the change
						if (k >= kLo && k <= kHi) {
							mean += target[k];
						}
					}
					mean /= std::max(1, kHi - kLo + 1);  // shape only, not level
					for (int k = 0; k <= half; ++k) {
						const float d = std::clamp(target[k] - static_cast<float>(mean), -1.2f, 1.2f);
						spec[k] *= std::exp(a_amount * d);
					}
				}
			}
			for (int k = 1; k < half; ++k) {
				spec[kN - k] = std::conj(spec[k]);
			}
			spec[0] = cpx(spec[0].real(), 0.0f);
			spec[half] = cpx(spec[half].real(), 0.0f);
			FFT(spec, true);
			for (int i = 0; i < kN; ++i) {
				y[pos + i] += spec[i].real() * w[i];
				nrm[pos + i] += w[i] * w[i];
			}
		}
		for (std::size_t i = 0; i < a_x.size(); ++i) {
			const float nv = nrm[i + kN];
			const float v = nv > 1e-4f ? y[i + kN] / nv : a_x[i];
			a_x[i] = std::isfinite(v) ? v : a_x[i];
		}
	}

	void FlattenPulse(std::vector<float>& a_x, std::uint32_t a_sampleRate, float a_amount)
	{
		a_amount = std::clamp(a_amount, 0.0f, 1.0f);
		const std::size_t n = a_x.size();
		const auto        hop = std::max<std::size_t>(1, a_sampleRate / 200);  // 5 ms
		const std::size_t m = n / hop;
		if (a_amount <= 0.0f || m < 20) {
			return;
		}
		// loudness every 5 ms (10 ms RMS window), dB
		std::vector<double> csum(n + 1, 0.0);
		for (std::size_t i = 0; i < n; ++i) {
			csum[i + 1] = csum[i] + static_cast<double>(a_x[i]) * a_x[i];
		}
		std::vector<float> e(m);
		for (std::size_t j = 0; j < m; ++j) {
			const std::size_t c = j * hop + hop / 2;
			const std::size_t lo = c > hop ? c - hop : 0, hi = std::min(n, c + hop);
			e[j] = 10.0f * std::log10(static_cast<float>((csum[hi] - csum[lo]) / static_cast<double>(hi - lo)) + 1e-12f);
		}
		const float peak = *std::max_element(e.begin(), e.end());
		// zero-phase moving averages: ~40 ms (keeps the syllable swell, drops texture)
		// and ~300 ms (the phrase shape); quiet frames held at the gate so pauses
		// don't drag the averages down
		const float        floorDb = peak - 30.0f;
		std::vector<float> ec(m);
		for (std::size_t j = 0; j < m; ++j) {
			ec[j] = std::max(e[j], floorDb);
		}
		auto smooth = [&](int a_half) {
			std::vector<double> cs(m + 1, 0.0);
			for (std::size_t j = 0; j < m; ++j) {
				cs[j + 1] = cs[j] + ec[j];
			}
			std::vector<float> r(m);
			for (std::size_t j = 0; j < m; ++j) {
				const std::size_t lo = j > static_cast<std::size_t>(a_half) ? j - a_half : 0, hi = std::min(m, j + a_half + 1);
				r[j] = static_cast<float>((cs[hi] - cs[lo]) / static_cast<double>(hi - lo));
			}
			return r;
		};
		const auto syl = smooth(4);    // +-20 ms
		const auto slow = smooth(30);  // +-150 ms
		std::vector<float> gDb(m);
		for (std::size_t j = 0; j < m; ++j) {
			const float d = syl[j] - slow[j];  // the syllable-rate swing
			// full effect where the voice sounds, none in pauses (fading 18..26 dB under the peak)
			const float act = std::clamp((e[j] - (peak - 26.0f)) / 8.0f, 0.0f, 1.0f);
			gDb[j] = std::clamp(-a_amount * d * act, -8.0f, 6.0f);
		}
		// smooth the gain a touch and apply it, interpolated per sample
		std::vector<float> g(m);
		for (std::size_t j = 0; j < m; ++j) {
			const float a = gDb[j > 0 ? j - 1 : j], b = gDb[j], c = gDb[std::min(m - 1, j + 1)];
			g[j] = 0.25f * a + 0.5f * b + 0.25f * c;
		}
		double before = 0.0, after = 0.0;
		for (std::size_t i = 0; i < n; ++i) {
			const double pos = (static_cast<double>(i) - hop / 2.0) / static_cast<double>(hop);
			const auto   j0 = static_cast<std::size_t>(std::clamp(pos, 0.0, static_cast<double>(m - 1)));
			const auto   j1 = std::min(m - 1, j0 + 1);
			const float  f = static_cast<float>(std::clamp(pos - static_cast<double>(j0), 0.0, 1.0));
			const float  gain = std::pow(10.0f, (g[j0] + (g[j1] - g[j0]) * f) / 20.0f);
			before += static_cast<double>(a_x[i]) * a_x[i];
			a_x[i] *= gain;
			after += static_cast<double>(a_x[i]) * a_x[i];
		}
		if (after > 1e-12) {  // same overall loudness
			const float k = static_cast<float>(std::sqrt(before / after));
			for (auto& v : a_x) {
				v *= k;
			}
		}
	}
}
