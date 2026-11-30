#include "PCH.h"

#include "VoiceProfile.h"

#include "BridgeConfig.h"
#include "WavFile.h"

#include <SimpleIni.h>

namespace VoiceProfile
{
	namespace
	{
		constexpr float kTypicalMaleF0 = 115.0f;
		constexpr float kTypicalFemaleF0 = 205.0f;
		constexpr float kSexSplitF0 = 162.0f;  // below: male, above: female (children are the known miss)

		std::uint32_t Fnv1a(std::string_view a_s, std::uint32_t a_h = 2166136261u)
		{
			for (unsigned char c : a_s) {
				a_h = (a_h ^ c) * 16777619u;
			}
			return a_h;
		}

		std::string Lower(std::string_view a_s)
		{
			std::string out(a_s);
			std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return out;
		}

		// "female..." beats "male..." because "female" contains "male"
		char SexFromName(std::string_view a_name)
		{
			// only the explicit words: "man" alone would also match "commander", "shaman"...
			const auto n = Lower(a_name);
			if (n.find("female") != std::string::npos) {
				return 'f';
			}
			if (n.find("male") != std::string::npos) {
				return 'm';
			}
			return '?';
		}

		// Median pitch of the voiced frames by normalised autocorrelation, after a
		// 4x box decimation (plenty for 60-420 Hz and ~40x cheaper).
		float EstimateF0(const std::vector<float>& a_pcm, std::uint32_t a_rate)
		{
			if (a_pcm.empty() || a_rate < 8000) {
				return 0.0f;
			}
			const std::uint32_t dec = std::max<std::uint32_t>(1, a_rate / 11025);
			const float         sr = static_cast<float>(a_rate) / static_cast<float>(dec);
			std::vector<float>  x;
			x.reserve(a_pcm.size() / dec + 1);
			for (std::size_t i = 0; i + dec <= a_pcm.size(); i += dec) {
				float s = 0.0f;
				for (std::uint32_t k = 0; k < dec; ++k) {
					s += a_pcm[i + k];
				}
				x.push_back(s / static_cast<float>(dec));
			}

			const auto frame = static_cast<std::size_t>(sr * 0.04f);
			const auto hop = static_cast<std::size_t>(sr * 0.01f);
			const auto minLag = static_cast<std::size_t>(sr / 420.0f);
			const auto maxLag = static_cast<std::size_t>(sr / 60.0f);
			if (x.size() < frame + maxLag) {
				return 0.0f;
			}

			// loudness gate: frames quieter than 15% of the loudest RMS are skipped
			float peakRms = 0.0f;
			for (std::size_t s = 0; s + frame <= x.size(); s += hop) {
				double e = 0.0;
				for (std::size_t i = 0; i < frame; ++i) {
					e += static_cast<double>(x[s + i]) * x[s + i];
				}
				peakRms = std::max(peakRms, static_cast<float>(std::sqrt(e / frame)));
			}
			if (peakRms < 1e-4f) {
				return 0.0f;
			}

			std::vector<float> pitches;
			for (std::size_t s = 0; s + frame + maxLag <= x.size(); s += hop) {
				double e0 = 0.0;
				for (std::size_t i = 0; i < frame; ++i) {
					e0 += static_cast<double>(x[s + i]) * x[s + i];
				}
				if (std::sqrt(e0 / frame) < 0.15f * peakRms) {
					continue;
				}
				float       best = 0.0f;
				std::size_t bestLag = 0;
				for (std::size_t lag = minLag; lag <= maxLag; ++lag) {
					double c = 0.0, e1 = 0.0;
					for (std::size_t i = 0; i < frame; ++i) {
						c += static_cast<double>(x[s + i]) * x[s + i + lag];
						e1 += static_cast<double>(x[s + i + lag]) * x[s + i + lag];
					}
					const float r = static_cast<float>(c / std::sqrt(e0 * e1 + 1e-12));
					if (r > best) {
						best = r;
						bestLag = lag;
					}
				}
				if (best > 0.55f && bestLag > 0) {
					pitches.push_back(sr / static_cast<float>(bestLag));
				}
			}
			if (pitches.size() < 5) {
				return 0.0f;
			}
			auto mid = pitches.begin() + static_cast<std::ptrdiff_t>(pitches.size() / 2);
			std::nth_element(pitches.begin(), mid, pitches.end());
			return *mid;
		}

		// Brightness from the RMS frequency (sqrt of first-difference power over
		// signal power), compared with ~800 Hz. Wordless SPV clips measure 370-870 Hz;
		// spoken lines with consonants run brighter. Not calibrated on real Skyrim
		// samples yet, so its pull is kept small.
		float EstimateBrightness(const std::vector<float>& a_pcm, std::uint32_t a_rate)
		{
			if (a_pcm.size() < 2 || a_rate == 0) {
				return 0.0f;
			}
			double p = 0.0, d = 0.0;
			for (std::size_t i = 1; i < a_pcm.size(); ++i) {
				p += static_cast<double>(a_pcm[i]) * a_pcm[i];
				const double diff = static_cast<double>(a_pcm[i]) - a_pcm[i - 1];
				d += diff * diff;
			}
			if (p < 1e-9) {
				return 0.0f;
			}
			const double rmsHz = static_cast<double>(a_rate) / (2.0 * 3.14159265358979) * std::sqrt(d / p);
			return std::clamp(static_cast<float>(std::log2(rmsHz / 800.0) * 0.2), -0.15f, 0.15f);
		}

		struct Nudge
		{
			const char* key;
			float       pitch = 1.0f;  // multiplier
			float       throat = 0.0f;
			float       breath = 0.0f;
			float       brightness = 0.0f;
			float       expression = 0.0f;
			float       speed = 1.0f;  // multiplier
		};

		// Skyrim voice-type names -> small character offsets. Applied when the name
		// reaches us (it is not guaranteed to: SkyrimNet may only send audio).
		constexpr std::array kNudges{
			Nudge{ "child", 1.25f, -0.6f, 0.0f, 0.1f, 0.2f, 1.08f },
			Nudge{ "old", 0.97f, 0.2f, 0.12f, -0.05f, -0.15f, 0.92f },
			Nudge{ "young", 1.04f, -0.1f, 0.0f, 0.05f, 0.15f, 1.03f },
			Nudge{ "orc", 0.96f, 0.3f, 0.05f, -0.15f, 0.0f, 1.0f },
			Nudge{ "brute", 0.95f, 0.3f, 0.0f, -0.1f, -0.2f, 0.97f },
			Nudge{ "nord", 1.0f, 0.1f, 0.0f, 0.0f, 0.0f, 1.0f },
			Nudge{ "khajiit", 1.0f, 0.0f, 0.1f, 0.0f, 0.1f, 0.97f },
			Nudge{ "argonian", 1.0f, 0.05f, 0.15f, -0.1f, 0.0f, 1.0f },
			Nudge{ "haughty", 1.02f, -0.05f, 0.0f, 0.15f, 0.15f, 0.95f },
			Nudge{ "darkelf", 0.99f, 0.0f, 0.03f, -0.05f, -0.1f, 1.0f },
			Nudge{ "sultry", 0.98f, 0.0f, 0.3f, -0.05f, 0.1f, 0.92f },
			Nudge{ "seductive", 0.98f, 0.0f, 0.3f, -0.05f, 0.1f, 0.92f },
			Nudge{ "drunk", 0.98f, 0.05f, 0.1f, -0.1f, 0.4f, 0.9f },
			Nudge{ "coward", 1.05f, -0.05f, 0.05f, 0.0f, 0.15f, 1.08f },
			Nudge{ "condescending", 1.0f, 0.0f, 0.0f, 0.05f, 0.15f, 0.95f },
			Nudge{ "commander", 0.98f, 0.1f, 0.0f, 0.05f, -0.15f, 1.0f },
			Nudge{ "soldier", 0.99f, 0.05f, 0.0f, 0.05f, -0.15f, 1.02f },
			Nudge{ "guard", 0.99f, 0.05f, 0.0f, 0.0f, -0.1f, 1.0f },
			Nudge{ "sly", 1.0f, 0.0f, 0.1f, 0.0f, 0.05f, 0.95f },
			Nudge{ "shrill", 1.08f, -0.15f, 0.0f, 0.2f, 0.1f, 1.05f },
			Nudge{ "eager", 1.02f, 0.0f, 0.0f, 0.05f, 0.2f, 1.06f },
			Nudge{ "eventoned", 1.0f, 0.0f, 0.0f, 0.0f, -0.1f, 1.0f },
			Nudge{ "dragon", 0.85f, 0.6f, 0.1f, -0.2f, -0.1f, 0.85f },
		};

		std::vector<std::string> SplitList(const std::string& a_list)
		{
			std::vector<std::string> out;
			std::string              cur;
			for (char c : a_list + ",") {
				if (c == ',' || c == ';') {
					while (!cur.empty() && std::isspace(static_cast<unsigned char>(cur.back()))) {
						cur.pop_back();
					}
					if (!cur.empty()) {
						out.push_back(Lower(cur));
					}
					cur.clear();
				} else if (!(cur.empty() && std::isspace(static_cast<unsigned char>(c)))) {
					cur += c;
				}
			}
			return out;
		}

		char PackSex(const VoicePacks::Pack& a_pack)
		{
			if (a_pack.sex == "male") {
				return 'm';
			}
			if (a_pack.sex == "female") {
				return 'f';
			}
			return SexFromName(a_pack.name);  // '?' = fits either
		}

		// SPV's DefaultMale / DefaultFemale (and packs made with synth_voicepack.py) are
		// synthesised hums: fine as a fallback, but their phrases sound like babble
		bool Synthesised(const VoicePacks::Pack& a_pack)
		{
			return Lower(a_pack.description).find("synthes") != std::string::npos || Lower(a_pack.name).starts_with("default");
		}

		std::shared_ptr<const VoicePacks::Pack> PickPack(char a_sex, std::uint32_t a_seed)
		{
			auto all = VoicePacks::All();
			if (all.empty()) {
				return nullptr;
			}
			const auto cfg = BridgeConfig::Get();
			const auto allow = SplitList(a_sex == 'f' ? cfg.packsFemale : cfg.packsMale);

			if (cfg.realVoicesOnly && allow.empty()) {
				std::vector<std::shared_ptr<const VoicePacks::Pack>> real;
				std::ranges::copy_if(all, std::back_inserter(real), [](const auto& a_p) { return !Synthesised(*a_p); });
				if (!real.empty()) {
					all = std::move(real);
				}
			}

			std::vector<std::shared_ptr<const VoicePacks::Pack>> pool;
			for (const auto& p : all) {
				if (!allow.empty()) {
					if (std::ranges::find(allow, Lower(p->name)) != allow.end()) {
						pool.push_back(p);
					}
					continue;
				}
				const char ps = PackSex(*p);
				if (ps == a_sex || ps == '?' || a_sex == '?') {
					pool.push_back(p);
				}
			}
			if (pool.empty()) {
				pool = all;
			}
			return pool[a_seed % pool.size()];
		}
	}

	std::string CleanHint(std::string_view a_text)
	{
		// keep the file stem only ("C:\...\FemaleEvenToned_01.wav" -> "femaleeventoned01")
		auto s = std::string(a_text);
		if (const auto slash = s.find_last_of("/\\"); slash != std::string::npos) {
			s = s.substr(slash + 1);
		}
		if (const auto dot = s.find_last_of('.'); dot != std::string::npos && dot > 0) {
			s = s.substr(0, dot);
		}
		std::string out;
		for (unsigned char c : s) {
			if (std::isalnum(c)) {
				out += static_cast<char>(std::tolower(c));
			}
		}
		if (out.size() > 40) {
			out.resize(40);
		}
		return out;
	}

	Profile FromReference(std::string_view a_audioBytes, std::string a_hint)
	{
		Profile p;
		p.hint = CleanHint(a_hint);
		p.seed = Fnv1a(a_audioBytes.substr(0, std::min<std::size_t>(a_audioBytes.size(), 1 << 20)), Fnv1a(p.hint));

		if (auto wav = Wav::LoadBytes(a_audioBytes, "reference sample"); wav && wav->HasPcm()) {
			p.f0 = EstimateF0(wav->pcm, wav->sampleRate);
			p.bright = EstimateBrightness(wav->pcm, wav->sampleRate);
		} else {
			logger::warn("Reference sample ({} bytes) is not a WAV this plugin can read; using the name and a hash", a_audioBytes.size());
		}

		p.sex = SexFromName(p.hint);
		if (p.sex == '?' && p.f0 > 0.0f) {
			p.sex = p.f0 < kSexSplitF0 ? 'm' : 'f';
		}
		if (p.sex == '?') {
			p.sex = (p.seed & 1) ? 'f' : 'm';
		}
		return p;
	}

	Profile FromName(std::string_view a_name)
	{
		Profile p;
		p.hint = CleanHint(a_name);
		p.seed = Fnv1a(p.hint);
		p.sex = SexFromName(p.hint);
		if (p.sex == '?') {
			p.sex = (p.seed & 1) ? 'f' : 'm';
		}
		return p;
	}

	std::string Encode(const Profile& a_p)
	{
		const int b = static_cast<int>(std::lround(a_p.bright * 100.0f));
		return std::format("spv1_{}_{}_{}{:02}_{:08x}{}{}", a_p.sex == 'f' ? 'f' : 'm', static_cast<int>(std::lround(a_p.f0)),
			b < 0 ? '-' : '+', std::abs(b), a_p.seed, a_p.hint.empty() ? "" : "_", a_p.hint);
	}

	std::optional<Profile> Decode(std::string_view a_id)
	{
		// spv1_<sex>_<f0>_<+bb>_<seed>[_<hint>]
		if (!a_id.starts_with("spv1_")) {
			return std::nullopt;
		}
		std::vector<std::string> parts;
		std::string              cur;
		for (char c : a_id.substr(5)) {
			if (c == '_' && parts.size() < 4) {
				parts.push_back(cur);
				cur.clear();
			} else {
				cur += c;
			}
		}
		parts.push_back(cur);
		if (parts.size() < 4 || parts[0].size() != 1) {
			return std::nullopt;
		}
		try {
			Profile p;
			p.sex = parts[0][0] == 'f' ? 'f' : 'm';
			p.f0 = static_cast<float>(std::stoi(parts[1]));
			p.bright = static_cast<float>(std::stoi(parts[2])) / 100.0f;
			p.seed = static_cast<std::uint32_t>(std::stoul(parts[3], nullptr, 16));
			p.hint = parts.size() > 4 ? CleanHint(parts[4]) : "";
			return p;
		} catch (...) {
			return std::nullopt;
		}
	}

	Profile Resolve(std::string_view a_voice)
	{
		if (auto p = Decode(a_voice)) {
			return *p;
		}
		return FromName(a_voice);
	}

	namespace
	{
		// Your own typed lines arrive under SkyrimNet's playerVoiceId. They get the
		// pack you picked in SilentProtagonistVoice, so they sound like your dialogue
		// choices. Both files are read through the game's Data folder (MO2's virtual
		// one in game) and re-read every few seconds, so a change in SPV's menu shows up.
		struct PlayerVoice
		{
			std::string voice;  // CleanHint form, empty = unknown
			std::string packMale, packFemale;
			int         spvMode = -1;  // 0.3.0: SilentProtagonistVoice.ini's [Voice] iMode (your Babble/Vocalize choice), -1 = not found
		};

		std::string ReadPlayerVoiceId()
		{
			std::ifstream in(std::filesystem::path("Data") / "SKSE" / "Plugins" / "SkyrimNet" / "config" / "SkyrimNet.yaml");
			std::string   line;
			while (std::getline(in, line)) {
				const auto at = line.find("playerVoiceId:");
				if (at == std::string::npos) {
					continue;
				}
				auto v = line.substr(at + 14);
				std::erase_if(v, [](char ch) { return ch == '"' || ch == '\'' || std::isspace(static_cast<unsigned char>(ch)); });
				return v;
			}
			return {};
		}

		PlayerVoice ReadPlayer()
		{
			const auto  bridge = BridgeConfig::Get();
			PlayerVoice p;
			p.voice = CleanHint(bridge.playerVoice.empty() ? ReadPlayerVoiceId() : bridge.playerVoice);
			p.packMale = bridge.playerPackMale;
			p.packFemale = bridge.playerPackFemale;
			CSimpleIniA ini;
			ini.SetUnicode();
			if (ini.LoadFile((std::filesystem::path("Data") / "SKSE" / "Plugins" / "SilentProtagonistVoice.ini").string().c_str()) >= 0) {
				if (p.packMale.empty()) {
					p.packMale = ini.GetValue("Voice", "sPackMale", "");
				}
				if (p.packFemale.empty()) {
					p.packFemale = ini.GetValue("Voice", "sPackFemale", "");
				}
				const long mode = ini.GetLongValue("Voice", "iMode", -1);
				p.spvMode = mode >= 0 && mode <= 3 ? static_cast<int>(mode) : -1;
			}
			return p;
		}

		PlayerVoice CurrentPlayer()
		{
			static std::mutex                            lock;
			static PlayerVoice                           cached;
			static std::chrono::steady_clock::time_point at{};
			std::lock_guard                              guard(lock);
			const auto                                   now = std::chrono::steady_clock::now();
			if (at.time_since_epoch().count() == 0 || now - at > std::chrono::seconds(5)) {
				cached = ReadPlayer();
				at = now;
			}
			return cached;
		}
	}

	Voice Build(const Profile& a_p, const Settings::Config& a_base)
	{
		const auto bridge = BridgeConfig::Get();
		Voice      v;
		v.config = a_base;
		auto& c = v.config;

		// SPV's player-only behaviour does not apply to a server
		c.playback = Settings::Playback::kProcessed;
		// 0.3.0: the mode you chose in SilentProtagonistVoice (Babble, Vocalize...) applies to SkyrimNet's NPCs too, unless
		// SPVSkyrimNet.ini's [NPC] bOwnMode is on (then its own [Voice] iMode). Re-read every 5 s, so menu changes follow.
		if (const int m = CurrentPlayer().spvMode; m >= 0 && !bridge.ownMode) {
			c.mode = static_cast<Settings::Mode>(m);
		}
		c.maxLineSeconds = bridge.maxLineSeconds;
		c.emotionSource = Settings::EmotionSource::kTagsAndReply;

		// the player: your SPV pack, with no NPC-style pitch matching or variation
		if (const auto player = CurrentPlayer(); !player.voice.empty() && a_p.hint == player.voice) {
			const char sex = a_p.sex != '?' ? a_p.sex : (a_p.hint.starts_with("female") ? 'f' : 'm');
			const auto& name = sex == 'f' ? player.packFemale : player.packMale;
			v.pack = name.empty() ? nullptr : VoicePacks::Find(name);
			if (v.pack) {
				if (v.pack->modeOverride >= 0 && v.pack->modeOverride != static_cast<int>(c.mode)) {
					auto copy = std::make_shared<VoicePacks::Pack>(*v.pack);
					copy->modeOverride = -1;
					v.pack = std::move(copy);
				}
				v.summary = std::format("player pack '{}' (your SPV voice)", v.pack->name);
				return v;
			}
			// your pack is missing: fall through and pick one like for an NPC
		}

		// 1. follow the NPC's own pitch, relative to a typical voice of that sex
		float pitch = 1.0f, throat = 0.0f, breath = 0.0f, bright = 0.0f, expr = 0.0f, speed = 1.0f;
		if (a_p.f0 > 0.0f) {
			const float typical = a_p.sex == 'f' ? kTypicalFemaleF0 : kTypicalMaleF0;
			const float ratio = std::clamp(a_p.f0 / typical, 0.75f, 1.35f);
			pitch *= 1.0f + (ratio - 1.0f) * bridge.pitchFollow;
			throat += std::clamp(-(ratio - 1.0f) * 0.6f, -0.35f, 0.35f) * bridge.pitchFollow;
		}
		bright += a_p.bright;

		// 2. voice-type keywords, when SkyrimNet told us the name
		std::string nudged;
		for (const auto& n : kNudges) {
			if (!a_p.hint.empty() && a_p.hint.find(n.key) != std::string::npos) {
				pitch *= n.pitch;
				throat += n.throat;
				breath += n.breath;
				bright += n.brightness;
				expr += n.expression;
				speed *= n.speed;
				nudged += nudged.empty() ? n.key : std::string("+") + n.key;
			}
		}

		// 3. a little stable randomness so two voices on the same pack still differ
		std::mt19937 rng(a_p.seed);
		auto         uni = [&](float a_lo, float a_hi) { return std::uniform_real_distribution<float>(a_lo, a_hi)(rng) * bridge.variety; };
		pitch *= 1.0f + uni(-0.04f, 0.04f);
		throat += uni(-0.15f, 0.15f);
		breath += uni(0.0f, 0.12f);
		bright += uni(-0.1f, 0.1f);
		expr += uni(-0.25f, 0.25f);
		speed *= 1.0f + uni(-0.06f, 0.06f);

		c.pitch = std::clamp(c.pitch * pitch, 0.5f, 2.0f);
		c.throat = std::clamp(c.throat + throat, -1.0f, 1.0f);
		c.breath = std::clamp(c.breath + breath, 0.0f, 1.0f);
		c.brightness = std::clamp(c.brightness + bright, -1.0f, 1.0f);
		c.expression = std::clamp(c.expression + expr, 0.0f, 2.0f);
		c.speed = std::clamp(c.speed * speed, 0.4f, 2.5f);

		v.pack = PickPack(a_p.sex, a_p.seed);
		// the INI's [Voice] iMode decides for every NPC; a pack's own "Mode=" (voice.ini) is for the player mod
		if (v.pack && v.pack->modeOverride >= 0 && v.pack->modeOverride != static_cast<int>(c.mode)) {
			auto copy = std::make_shared<VoicePacks::Pack>(*v.pack);
			copy->modeOverride = -1;
			v.pack = std::move(copy);
		}
		v.summary = std::format("{} pack '{}' pitch {:.2f} throat {:+.2f} breath {:.2f} bright {:+.2f} expr {:.2f} speed {:.2f}{}",
			a_p.sex == 'f' ? "female" : "male", v.pack ? v.pack->name : "none", c.pitch, c.throat, c.breath, c.brightness,
			c.expression, c.speed, nudged.empty() ? "" : " (" + nudged + ")");
		return v;
	}
}
