#pragma once

// Settings that belong to the SkyrimNet bridge rather than to the voice engine.
// They live in the same SPVSkyrimNet.ini, in the [Server] and [NPC] sections;
// the engine's own sections ([Voice], [Character], [Emotion], ...) are read by
// Settings::Load exactly as in SPV.

namespace BridgeConfig
{
	struct Config
	{
		// [Server]
		bool        enabled = true;
		std::string host = "127.0.0.1";
		int         port = 7860;  // SkyrimNet's default OpenAI-compatible TTS endpoint

		// [NPC]
		float       readingSpeed = 3.0f;    // words per second; trailing silence keeps the subtitle up (0 = off)
		float       maxPadSeconds = 6.0f;   // longest silence added for reading time
		float       maxLineSeconds = 20.0f; // hard cap on one rendered chunk
		float       pitchFollow = 0.6f;     // 0 = ignore the NPC's real voice pitch, 1 = follow it fully
		float       variety = 1.0f;         // scale of the per-voice random variation
		bool        guessMood = true;       // keyword mood guess when SkyrimNet sends no emotion tag
		bool        useAudioTags = true;    // read [emotion-...] / [sfx-...] tags if SkyrimNet sends them
		bool        ownMode = false;        // 0.3.0: true = this INI's [Voice] iMode, not SilentProtagonistVoice's
		bool        realVoicesOnly = true;  // skip synthesised packs (SPV's DefaultMale/DefaultFemale): their murmurs sound like babble
		std::string packsMale;              // comma list of pack folders for male voices (empty = every male pack)
		std::string packsFemale;            // same for female voices
		int         sampleRate = 44100;

		// [Player] - your own typed lines, which SkyrimNet voices with its playerVoiceId
		std::string playerVoice;            // empty = SkyrimNet.yaml's playerVoiceId
		std::string playerPackMale;         // empty = SilentProtagonistVoice.ini's [Voice] sPackMale
		std::string playerPackFemale;       // empty = SilentProtagonistVoice.ini's [Voice] sPackFemale
	};

	[[nodiscard]] Config Get();
	void Load();  // reads Settings::IniPath(); adds missing keys with their defaults
}
