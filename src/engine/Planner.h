#pragma once

#include "Dsp.h"
#include "Emotion.h"
#include "Settings.h"
#include "TextAnalysis.h"
#include "VoicePacks.h"

// Text + mood + voice pack + settings -> a timed list of clips. Pure logic: no
// engine calls, so it can be tested outside the game.

namespace Planner
{
	struct PlannedClip
	{
		std::shared_ptr<Wav::Info> wav;
		float                      start = 0.0f;     // seconds from the start of the line
		float                      pitch = 1.0f;     // playback rate at the start of the clip
		float                      pitchEnd = 1.0f;  // ...and at its end (a glide; engine playback uses `pitch` only)
		float                      tremble = 0.0f;   // pitch wobble depth (fear)
		float                      volume = 1.0f;    // 0..1 before the voice slider
		int                        vowel = 0;        // phoneme shape used while this clip sounds
		bool                       reaction = false; // an emotion clip rather than speech
		float                      stretch = 1.0f;   // longer without changing pitch (processed playback, babble blend)
		float                      soften = 0.0f;    // 0..1 rounded onset/release (processed playback, babble blend)
		int                        phrase = -1;      // babble syllables of one phrase share a number (the hum joins them)
		bool                       keepFormants = false;  // processed playback: pitch/length via PSOLA so the voice's resonances stay put

		[[nodiscard]] float AvgPitch() const { return 0.5f * (pitch + pitchEnd); }
		[[nodiscard]] float Length() const { return wav ? wav->duration * stretch / AvgPitch() : 0.0f; }
		// clip-file time at a moment since the clip started (for the mouth)
		[[nodiscard]] float FileTime(float a_sinceStart) const { return a_sinceStart * AvgPitch() / stretch; }
	};

	// a soft breath in, drawn by processed playback (no file: it's made at runtime)
	struct Breath
	{
		float start = 0.0f;
		float length = 0.3f;
		float level = 0.0f;  // linear, relative to the clips' volume
	};

	struct Plan
	{
		std::vector<PlannedClip> clips;
		std::vector<Breath>      breaths;  // processed playback only
		float                    room = 0.0f;  // 0..1 small-room ambience (processed playback only)
		float                    hum = 0.0f;   // 0..1 hum between syllables + evened peaks (processed playback only)
		float                    blur = 0.0f;  // 0..1 spectral blur over the whole line (processed playback only)
		float                    length = 0.0f;
		Text::Tone               tone = Text::Tone::kStatement;
		Emotion::Mood            mood;
		Dsp::Character           character;  // timbre for processed playback
		std::string              summary;    // for the log / menu

		[[nodiscard]] bool Empty() const { return clips.empty(); }
	};

	Plan Build(const Text::Line& a_line, const Emotion::Mood& a_mood, const VoicePacks::Pack& a_pack, std::mt19937& a_rng);

	// the same with an explicit configuration (one per SkyrimNet voice)
	Plan Build(const Text::Line& a_line, const Emotion::Mood& a_mood, const VoicePacks::Pack& a_pack, std::mt19937& a_rng,
		const Settings::Config& a_config);
}
