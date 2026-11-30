#pragma once

// All user-facing options. Read from / written to
// Data\SKSE\Plugins\SilentProtagonistVoice.ini, edited live from the
// SKSE Menu Framework page.

namespace Settings
{
	enum class Mode : int
	{
		kAuto = 0,    // short lines use a phrase clip if the pack has one, the rest babble
		kBabble = 1,  // chain syllable blips, count follows sentence length
		kPhrase = 2,  // one (or two) whole pre-recorded clips picked by length
		kVocalize = 3 // one whole vocalization per sentence, shaped by the mood, with pauses between
	};

	enum class Playback : int
	{
		kProcessed = 0,  // own audio output: full voice shaping (throat, breath, brightness, glides)
		kEngine = 1,     // the game's sound engine: 3D positioned, pitch only
		kAudioUtil = 2   // AudioUtil plays the clips and drives the mouth
	};

	enum class EmotionSource : int
	{
		kOff = 0,
		kTags = 1,         // only speech-check tags like (Intimidate) / (Persuade)
		kTagsAndReply = 2  // tags, else the mood of the NPC's scripted reply
	};

	enum class Reactions : int
	{
		kOff = 0,
		kShortLines = 1,  // a short emotional line is one reaction clip ("Hmph.")
		kLeadIn = 2       // ...and longer emotional lines open with one
	};

	// The playable races, in the order the menu lists them. kOther covers modded races.
	enum class Race : int
	{
		kArgonian = 0,
		kBreton,
		kDarkElf,
		kHighElf,
		kImperial,
		kKhajiit,
		kNord,
		kOrc,
		kRedguard,
		kWoodElf,
		kOther,
		kTotal
	};
	inline constexpr int kRaceCount = static_cast<int>(Race::kTotal);
	inline constexpr std::array<const char*, kRaceCount> kRaceNames{ "Argonian", "Breton", "Dark Elf", "High Elf", "Imperial",
		"Khajiit", "Nord", "Orc", "Redguard", "Wood Elf", "Other races" };
	inline constexpr std::array<const char*, kRaceCount> kRaceKeys{ "Argonian", "Breton", "DarkElf", "HighElf", "Imperial",
		"Khajiit", "Nord", "Orc", "Redguard", "WoodElf", "Other" };

	// A race's voice: which pack each sex uses, and how the race shapes it. Empty pack
	// = the default pack for that sex. The shaping is added on top of the pack's own
	// voice.ini and the Voice character sliders.
	struct RaceVoice
	{
		std::string packMale;
		std::string packFemale;
		float       pitch = 1.0f;       // multiplies
		float       throat = 0.0f;      // added
		float       breath = 0.0f;      // added
		float       brightness = 0.0f;  // added
		float       expression = 0.0f;  // added
		float       speed = 1.0f;       // multiplies

		[[nodiscard]] bool operator==(const RaceVoice&) const = default;
	};

	[[nodiscard]] std::array<RaceVoice, kRaceCount> DefaultRaces();

	struct Config
	{
		// General
		bool  enabled = true;
		bool  waitForPlayer = true;   // NPC answers after the player finishes
		bool  allowSkip = true;       // clicking during the hum skips it
		float maxLineSeconds = 6.0f;  // hard cap on one player line
		float responseDelay = 0.12f;  // breath between the player finishing and the NPC starting

		// Voice
		std::string packMale = "SuddenDiceMale_AS049690";
		std::string packFemale = "SuddenDiceFemale_AS000834";
		bool        raceVoices = true;  // the player's race picks the pack and shapes the voice
		std::array<RaceVoice, kRaceCount> races = DefaultRaces();
		Mode        mode = Mode::kVocalize;
		float       volume = 0.85f;
		bool        followVoiceSlider = true;
		float       pitch = 1.0f;            // multiplies the pack's base pitch
		float       pitchVariation = 0.06f;  // +/- random fraction per clip
		bool        intonation = true;       // questions rise, statements fall

		// Voice character (Processed playback only, except Expression)
		float throat = 0.0f;      // -1 small/young .. +1 large/deep vocal tract (formant shift)
		float breath = 0.0f;      // 0 clear .. 1 whisper
		float brightness = 0.0f;  // -1 dark/muffled .. +1 bright/crisp
		float expression = 1.0f;  // 0 monotone .. 2 very animated (pitch movement)

		// Emotion
		EmotionSource emotionSource = EmotionSource::kTagsAndReply;
		float         emotionIntensity = 1.0f;
		int           emotionThreshold = 25;  // NPC reply emotion below this (0-100) counts as neutral
		Reactions     reactions = Reactions::kLeadIn;
		bool          faceExpression = true;
		float         faceIntensity = 0.6f;

		// Babble
		float syllablesPerBlip = 1.6f;
		float speed = 1.0f;
		int   maxBlips = 22;
		float commaPause = 0.14f;
		float overlap = 0.12f;
		float blend = 0.7f;  // processed playback: babble syllables ring softly into each other
		float hum = 0.0f;       // processed playback: a soft continuous hum joins the syllables, peaks evened out
		float blur = 0.0f;      // processed playback: Gaussian blur of the line's spectrogram - everything gets fuzzy and alike
		float breaths = 0.5f;   // processed playback: soft breaths before longer lines and between sentences
		float room = 0.3f;      // processed playback: small-room ambience

		// Phrase
		int  shortMaxSyllables = 4;
		int  mediumMaxSyllables = 12;
		bool chainLongLines = true;
		// vocalize mode
		int   maxVocalizations = 3;   // sentences voiced per line (longer lines fold the rest into the last one)
		float vocalPause = 0.45f;     // seconds between vocalizations
		bool  toneLeadIns = true;     // "?!" opens with a puzzled sound, "!" with a lively one

		// Lip sync
		bool  lipSync = true;
		float lipGain = 1.0f;
		float jawOpen = 0.7f;
		bool  vowelShapes = true;
		bool  expressiveBrows = true;
		float mouthSmoothing = 0.035f;  // seconds

		// Advanced
		Playback playback = Playback::kProcessed;
		bool     debugLog = false;
	};

	Config& Get();
	std::mutex& Lock();

	// a copy under the lock
	Config Snapshot();

	void Load();
	void Save();

	std::filesystem::path IniPath();
}
