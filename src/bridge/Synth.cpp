#include "PCH.h"

#include "Synth.h"

#include "BridgeConfig.h"
#include "Planner.h"
#include "Render.h"
#include "Settings.h"
#include "TextAnalysis.h"
#include "VoiceProfile.h"

#include <regex>

namespace Synth
{
	namespace
	{
		using Emotion::Type;

		struct Tags
		{
			std::optional<Emotion::Mood> mood;
			float pitch = 1.0f;
			float speed = 1.0f;
			float volume = 1.0f;
			float expression = 0.0f;
			float breath = 0.0f;
			float hum = -1.0f;  // -1 = leave the INI value
			std::string names;  // for the log
		};

		struct EmotionTag
		{
			const char* name;
			Type        type;
			float       strength;
		};

		// SkyrimNet's allowed audio tags (OpenAICompatibleTTS.yaml) -> Skyrim's eight emotions
		constexpr std::array kEmotionTags{
			EmotionTag{ "affection", Type::kHappy, 0.4f },
			EmotionTag{ "amusement", Type::kHappy, 0.6f },
			EmotionTag{ "anger", Type::kAnger, 0.75f },
			EmotionTag{ "arousal", Type::kHappy, 0.3f },
			EmotionTag{ "awe", Type::kSurprise, 0.5f },
			EmotionTag{ "bitterness", Type::kAnger, 0.4f },
			EmotionTag{ "confusion", Type::kPuzzled, 0.6f },
			EmotionTag{ "contemplation", Type::kPuzzled, 0.3f },
			EmotionTag{ "contentment", Type::kHappy, 0.4f },
			EmotionTag{ "determination", Type::kAnger, 0.25f },
			EmotionTag{ "disgust", Type::kDisgust, 0.7f },
			EmotionTag{ "elation", Type::kHappy, 0.8f },
			EmotionTag{ "enthusiasm", Type::kHappy, 0.6f },
			EmotionTag{ "fear", Type::kFear, 0.75f },
			EmotionTag{ "helplessness", Type::kSad, 0.5f },
			EmotionTag{ "longing", Type::kSad, 0.4f },
			EmotionTag{ "pride", Type::kHappy, 0.4f },
			EmotionTag{ "relief", Type::kHappy, 0.4f },
			EmotionTag{ "sadness", Type::kSad, 0.7f },
			EmotionTag{ "shame", Type::kSad, 0.5f },
			EmotionTag{ "surprise", Type::kSurprise, 0.7f },
			// sfx tags that carry a mood
			EmotionTag{ "laughter", Type::kHappy, 0.65f },
			EmotionTag{ "crying", Type::kSad, 0.9f },
			EmotionTag{ "screaming", Type::kFear, 0.9f },
			EmotionTag{ "sigh", Type::kSad, 0.4f },
			EmotionTag{ "sniff", Type::kSad, 0.3f },
		};

		std::string Lower(std::string_view a_s)
		{
			std::string out(a_s);
			std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return out;
		}

		// Finds tags in any of the shapes a TTS front end uses ([emotion-anger],
		// <emotion-anger>, <|emotion-anger|>, (sfx-sigh), {style-whispering}) or
		// bare, removes them from the text, and turns them into voice changes.
		Tags TakeTags(std::string& a_text, bool a_apply)
		{
			static const std::regex kTag(
				R"((?:<\|?|\[|\(|\{)?\s*\b(emotion|prosody|style|sfx)[-_:]([a-z_]+)\b\s*(?:\|?>|\]|\)|\})?)",
				std::regex::icase);
			Tags        tags;
			std::string out;
			auto        begin = std::sregex_iterator(a_text.begin(), a_text.end(), kTag);
			std::size_t last = 0;
			for (auto it = begin; it != std::sregex_iterator(); ++it) {
				const auto& m = *it;
				out += a_text.substr(last, static_cast<std::size_t>(m.position()) - last);
				last = static_cast<std::size_t>(m.position() + m.length());
				const auto kind = Lower(m[1].str());
				const auto name = Lower(m[2].str());
				tags.names += (tags.names.empty() ? "" : " ") + kind + "-" + name;
				if (!a_apply) {
					continue;
				}
				if (kind == "emotion" || kind == "sfx") {
					for (const auto& e : kEmotionTags) {
						if (name == e.name && !tags.mood) {
							tags.mood = Emotion::Mood{ e.type, e.strength, "tag" };
						}
					}
					if (name == "humming") {
						tags.hum = 0.6f;
					}
				} else if (kind == "style") {
					if (name == "whispering") {
						tags.breath += 0.6f;
						tags.volume *= 0.6f;
					} else if (name == "shouting") {
						tags.expression += 0.4f;
						tags.volume *= 1.1f;
					} else if (name == "singing") {
						tags.hum = 0.5f;
						tags.expression += 0.5f;
					}
				} else if (kind == "prosody") {
					if (name == "speed_very_slow") {
						tags.speed *= 0.7f;
					} else if (name == "speed_slow") {
						tags.speed *= 0.85f;
					} else if (name == "speed_fast") {
						tags.speed *= 1.15f;
					} else if (name == "speed_very_fast") {
						tags.speed *= 1.3f;
					} else if (name == "pitch_low") {
						tags.pitch *= 0.93f;
					} else if (name == "pitch_high") {
						tags.pitch *= 1.07f;
					} else if (name == "expressive_high") {
						tags.expression += 0.4f;
					} else if (name == "expressive_low") {
						tags.expression -= 0.4f;
					}
				}
			}
			out += a_text.substr(std::min(last, a_text.size()));
			a_text = std::move(out);
			return tags;
		}

		struct Cue
		{
			const char* text;
			Type        type;
		};

		// A light mood guess for when SkyrimNet sends no tags. Matched on the lower-cased
		// line padded with spaces, so " hate " needs a whole word.
		constexpr std::array kCues{
			Cue{ " damn", Type::kAnger }, Cue{ " fool", Type::kAnger }, Cue{ " idiot", Type::kAnger },
			Cue{ "how dare", Type::kAnger }, Cue{ " bastard", Type::kAnger }, Cue{ "curse you", Type::kAnger },
			Cue{ "get out", Type::kAnger }, Cue{ " enough!", Type::kAnger }, Cue{ " insolent", Type::kAnger },
			Cue{ "you'll pay", Type::kAnger }, Cue{ "milk-drinker", Type::kAnger }, Cue{ " s'wit", Type::kAnger },
			Cue{ " fetcher", Type::kAnger }, Cue{ " hate ", Type::kAnger }, Cue{ " furious", Type::kAnger },
			Cue{ " angry", Type::kAnger }, Cue{ " outrage", Type::kAnger },

			Cue{ " disgusting", Type::kDisgust }, Cue{ " filth", Type::kDisgust }, Cue{ " vile", Type::kDisgust },
			Cue{ " revolting", Type::kDisgust }, Cue{ " stench", Type::kDisgust }, Cue{ " foul ", Type::kDisgust },
			Cue{ " wretched", Type::kDisgust }, Cue{ " ugh", Type::kDisgust }, Cue{ " gross", Type::kDisgust },

			Cue{ " help!", Type::kFear }, Cue{ " run!", Type::kFear }, Cue{ "please don't", Type::kFear },
			Cue{ " scared", Type::kFear }, Cue{ " afraid", Type::kFear }, Cue{ " terrified", Type::kFear },
			Cue{ "spare me", Type::kFear }, Cue{ " mercy", Type::kFear }, Cue{ "don't hurt", Type::kFear },
			Cue{ " frightened", Type::kFear }, Cue{ "gods help", Type::kFear },

			Cue{ " sorry", Type::kSad }, Cue{ " miss her", Type::kSad }, Cue{ " miss him", Type::kSad },
			Cue{ " lost ", Type::kSad }, Cue{ " died", Type::kSad }, Cue{ " grief", Type::kSad },
			Cue{ " alone", Type::kSad }, Cue{ " sad ", Type::kSad }, Cue{ " tears", Type::kSad },
			Cue{ " mourn", Type::kSad }, Cue{ "forgive me", Type::kSad }, Cue{ " hopeless", Type::kSad },

			Cue{ " wonderful", Type::kHappy }, Cue{ " glad", Type::kHappy }, Cue{ "thank you", Type::kHappy },
			Cue{ " thanks", Type::kHappy }, Cue{ " haha", Type::kHappy }, Cue{ " excellent", Type::kHappy },
			Cue{ " splendid", Type::kHappy }, Cue{ " delighted", Type::kHappy }, Cue{ " happy", Type::kHappy },
			Cue{ " cheers", Type::kHappy }, Cue{ " welcome", Type::kHappy }, Cue{ " friend", Type::kHappy },

			Cue{ "by the gods", Type::kSurprise }, Cue{ "by the nine", Type::kSurprise }, Cue{ "by ysmir", Type::kSurprise },
			Cue{ "by talos", Type::kSurprise }, Cue{ " impossible", Type::kSurprise }, Cue{ " unbelievable", Type::kSurprise },
			Cue{ " incredible", Type::kSurprise }, Cue{ " what?!", Type::kSurprise }, Cue{ " really?", Type::kSurprise },

			Cue{ " hmm", Type::kPuzzled }, Cue{ "what do you mean", Type::kPuzzled }, Cue{ " strange", Type::kPuzzled },
			Cue{ " odd ", Type::kPuzzled }, Cue{ " curious", Type::kPuzzled }, Cue{ "don't understand", Type::kPuzzled },
			Cue{ " huh", Type::kPuzzled },
		};

		std::optional<Emotion::Mood> GuessMood(std::string_view a_text)
		{
			const auto t = " " + Lower(a_text) + " ";
			std::array<int, static_cast<int>(Type::kTotal)> score{};
			for (const auto& c : kCues) {
				if (t.find(c.text) != std::string::npos) {
					++score[static_cast<int>(c.type)];
				}
			}
			const auto best = std::ranges::max_element(score);
			if (*best == 0) {
				return std::nullopt;
			}
			const auto type = static_cast<Type>(best - score.begin());
			const bool loud = t.find('!') != std::string::npos;
			const float strength = std::min(0.8f, 0.35f + 0.15f * static_cast<float>(*best) + (loud ? 0.1f : 0.0f));
			return Emotion::Mood{ type, strength, "guess" };
		}

		std::vector<float> Silence(float a_seconds, std::uint32_t a_rate)
		{
			return std::vector<float>(static_cast<std::size_t>(a_seconds * static_cast<float>(a_rate)), 0.0f);
		}

		void Put16(std::string& a_out, std::uint16_t a_v) { a_out.append(reinterpret_cast<const char*>(&a_v), 2); }
		void Put32(std::string& a_out, std::uint32_t a_v) { a_out.append(reinterpret_cast<const char*>(&a_v), 4); }

		std::string EncodePcm(const std::vector<float>& a_samples)
		{
			std::string out;
			out.reserve(a_samples.size() * 2);
			for (float s : a_samples) {
				const auto i = static_cast<std::int16_t>(std::lround(std::clamp(s, -1.0f, 1.0f) * 32767.0f));
				out.append(reinterpret_cast<const char*>(&i), 2);
			}
			return out;
		}
	}

	std::string EncodeWav(const std::vector<float>& a_samples, std::uint32_t a_rate)
	{
		const auto  pcm = EncodePcm(a_samples);
		std::string out;
		out.reserve(44 + pcm.size());
		out += "RIFF";
		Put32(out, static_cast<std::uint32_t>(36 + pcm.size()));
		out += "WAVEfmt ";
		Put32(out, 16);
		Put16(out, 1);  // PCM
		Put16(out, 1);  // mono
		Put32(out, a_rate);
		Put32(out, a_rate * 2);
		Put16(out, 2);
		Put16(out, 16);
		out += "data";
		Put32(out, static_cast<std::uint32_t>(pcm.size()));
		out += pcm;
		return out;
	}

	Result Speak(const Request& a_request)
	{
		const auto bridge = BridgeConfig::Get();
		const bool raw = Lower(a_request.format) == "pcm";
		const auto rate = raw ? 24000u : static_cast<std::uint32_t>(bridge.sampleRate);

		std::string text = a_request.text;
		const auto  tags = TakeTags(text, bridge.useAudioTags);

		const auto profile = VoiceProfile::Resolve(a_request.voice);
		auto       voice = VoiceProfile::Build(profile, Settings::Snapshot());
		auto&      cfg = voice.config;

		cfg.pitch = std::clamp(cfg.pitch * tags.pitch, 0.5f, 2.0f);
		cfg.speed = std::clamp(cfg.speed * tags.speed * std::clamp(a_request.speed, 0.25f, 4.0f), 0.4f, 2.5f);
		cfg.volume = std::clamp(cfg.volume * tags.volume, 0.0f, 1.0f);
		cfg.expression = std::clamp(cfg.expression + tags.expression, 0.0f, 2.0f);
		cfg.breath = std::clamp(cfg.breath + tags.breath, 0.0f, 1.0f);
		if (tags.hum >= 0.0f) {
			cfg.hum = tags.hum;
		}

		auto line = Text::Analyze(text);
		auto mood = tags.mood;
		if (!mood && bridge.guessMood) {
			mood = GuessMood(text);
		}
		// only a sound tag ("[sfx-laughter]") and no words: voice it as one short reaction
		if (line.Silent() && mood) {
			line = Text::Analyze("Hm.");
		}

		Result res;
		res.contentType = raw ? "audio/pcm" : "audio/wav";
		std::vector<float> samples;

		if (!voice.pack) {
			res.summary = "no voice packs found; returned silence";
			samples = Silence(0.3f, rate);
		} else if (line.Silent()) {
			res.summary = "nothing to say; returned silence";
			samples = Silence(0.2f, rate);
		} else {
			std::mt19937 rng(std::random_device{}());
			const auto   plan = Planner::Build(line, mood.value_or(Emotion::Mood{}), *voice.pack, rng, cfg);
			samples = Render::Mix(plan, rate);

			// keep the subtitle up long enough to read: SkyrimNet shows it while the audio plays
			if (bridge.readingSpeed > 0.0f) {
				const float sound = static_cast<float>(samples.size()) / static_cast<float>(rate);
				const float wanted = static_cast<float>(line.words) / bridge.readingSpeed;
				const float pad = std::clamp(wanted - sound, 0.0f, bridge.maxPadSeconds);
				samples.resize(samples.size() + static_cast<std::size_t>(pad * static_cast<float>(rate)), 0.0f);
			}
			res.summary = plan.summary;
		}

		res.seconds = static_cast<float>(samples.size()) / static_cast<float>(rate);
		res.bytes = raw ? EncodePcm(samples) : EncodeWav(samples, rate);
		res.summary = std::format("{} | {} | {}{}", voice.summary, res.summary,
			mood ? std::format("{} {:.0f}% ({})", Emotion::Name(mood->type), mood->strength * 100.0f, mood->source) : "neutral"s,
			tags.names.empty() ? "" : " | tags: " + tags.names);
		return res;
	}
}
