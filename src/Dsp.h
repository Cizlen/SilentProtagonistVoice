#pragma once

// Offline voice shaping for short clips. Pure math, no engine calls, so it can
// run on any thread and be tested outside the game.
//
//   Shape()   changes the timbre but keeps pitch and length:
//             throat     - moves the formants (vocal-tract size) without moving pitch
//             brightness - tilts the spectrum (dark/muffled .. bright/crisp)
//             breath     - blends in aspiration noise shaped like the voice
//   Repitch() changes pitch (and so length), with a glide from start to end
//             pitch and optional tremble.
//   Stretch() changes length but keeps pitch (WSOLA), for babble that rings
//             into the next syllable.
//   Soften()  rounds a clip's onset and release so overlapping clips melt
//             together while each keeps its peak.

namespace Dsp
{
	struct Character
	{
		float throat = 0.0f;      // -1 .. +1
		float breath = 0.0f;      //  0 .. 1
		float brightness = 0.0f;  // -1 .. +1

		[[nodiscard]] bool Neutral() const
		{
			return std::fabs(throat) < 0.01f && breath < 0.01f && std::fabs(brightness) < 0.01f;
		}
	};

	std::vector<float> Shape(const std::vector<float>& a_in, std::uint32_t a_sampleRate, const Character& a_character);

	std::vector<float> Repitch(const std::vector<float>& a_in, std::uint32_t a_sampleRate, float a_pitchStart, float a_pitchEnd,
		float a_trembleDepth = 0.0f, float a_trembleHz = 6.0f);

	std::vector<float> Stretch(const std::vector<float>& a_in, std::uint32_t a_sampleRate, float a_factor);

	// Pitch marks of a clip: one per pitch period in voiced parts (on the waveform's
	// main peak of each period), every 5 ms in unvoiced parts. Computed once per clip.
	struct PitchMarks
	{
		std::vector<std::int32_t> pos;     // sample positions, ascending
		std::vector<float>        period;  // samples; for unvoiced marks the fixed 5 ms hop
		std::vector<std::uint8_t> voiced;
		std::size_t               length = 0;  // samples of the analysed clip
		std::size_t               voicedCount = 0;
	};

	PitchMarks AnalyzePitch(const std::vector<float>& a_in, std::uint32_t a_sampleRate);

	// TD-PSOLA: pitch (glide a_pitchStart -> a_pitchEnd, optional tremble) and length
	// (a_stretch) changed in one pass by re-spacing pitch-period grains. The grains
	// keep their own shape, so the voice's resonances (its identity) stay where they
	// are. Output length = input * a_stretch / average pitch, the same timing contract
	// as Stretch() followed by Repitch().
	std::vector<float> PitchTime(const std::vector<float>& a_in, std::uint32_t a_sampleRate, const PitchMarks& a_marks,
		float a_pitchStart, float a_pitchEnd, float a_stretch, float a_trembleDepth = 0.0f, float a_trembleHz = 6.0f);

	// median pitch (Hz) of a clip's voiced periods, 0 if none
	float MedianF0(const PitchMarks& a_marks, std::uint32_t a_sampleRate);

	// Pitch legato: like PitchTime, but the output pitch follows a target curve in Hz
	// (a_targetHz, one value per a_hop seconds of *final* output time) instead of a
	// fixed glide. a_keep (0..1) is the share of the clip's own pitch movement around
	// its median a_medianHz that survives, so the syllable stays human while its
	// overall course follows the line. Output length is the same as PitchTime with
	// pitch a_pitchAvg and a_stretch, so timing and lip sync don't change.
	std::vector<float> PitchTimeCurve(const std::vector<float>& a_in, std::uint32_t a_sampleRate, const PitchMarks& a_marks,
		float a_pitchAvg, float a_stretch, const std::vector<float>& a_targetHz, float a_hop, float a_medianHz, float a_keep);

	// Final pass for a whole babble line: the voice's spectral envelope (its vowel
	// colour) is smoothed over time (~a_seconds, loudness-weighted), so vowels flow
	// into one another like murmured speech instead of snapping syllable by
	// syllable. a_amount 0..1 is how far each moment moves toward the smoothed
	// colour. Pitch, harmonics and loudness are unchanged. In place.
	void SmoothColour(std::vector<float>& a_x, std::uint32_t a_sampleRate, float a_amount, float a_seconds);

	// Final pass for a whole babble line: softens the syllable-rate (~3-12 Hz)
	// loud-soft pulsing that makes babble tick, by a_amount (0..1) of its depth in
	// dB. The slower shape of a phrase and the fast texture inside syllables are
	// kept; pauses (well below the line's level) are left alone. In place.
	void FlattenPulse(std::vector<float>& a_x, std::uint32_t a_sampleRate, float a_amount);

	void Soften(std::vector<float>& a_buf, float a_amount);

	// a soft breath in: shaped, filtered noise, RMS 1 (scale it yourself)
	std::vector<float> Inhale(std::uint32_t a_sampleRate, float a_seconds, std::uint32_t a_seed);

	// 12 dB/octave low-pass, in place
	void LowPass(std::vector<float>& a_buf, std::uint32_t a_sampleRate, float a_cutoff);
	void HighPass(std::vector<float>& a_buf, std::uint32_t a_sampleRate, float a_cutoff);

	// Gaussian blur of the spectrogram (0..1): each moment's spectrum becomes a
	// weighted average of its neighbours in time (up to ~90 ms) and, a little, in
	// frequency, then the sound is rebuilt with its own phases - syllables lose
	// their hard edges and the line gets a fuzzy sameness
	void SpectralBlur(std::vector<float>& a_buf, std::uint32_t a_sampleRate, float a_amount);

	// small-room ambience mixed under the voice (0..1); appends the reverb tail
	void Room(std::vector<float>& a_buf, std::uint32_t a_sampleRate, float a_amount);

	// formant scale for a throat value: +1 -> 0.73 (deeper), -1 -> 1.37 (smaller)
	[[nodiscard]] inline float FormantFactor(float a_throat) { return std::exp2(-0.45f * std::clamp(a_throat, -1.0f, 1.0f)); }
}
