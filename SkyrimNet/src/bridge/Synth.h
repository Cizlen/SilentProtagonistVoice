#pragma once

// One SkyrimNet speech request -> one audio file. SkyrimNet already cuts the
// NPC's reply at sentence boundaries and only asks for audio once a sentence
// is complete, then plays the result on the NPC with its own lip sync and
// subtitles; so each call here is one finished sentence (or a few short ones).

namespace Synth
{
	struct Request
	{
		std::string text;            // may contain audio tags like [emotion-anger]
		std::string voice;           // a voice_id from VoiceProfile, or a plain voice name
		float       speed = 1.0f;    // OpenAI "speed"
		std::string format = "wav";  // "wav" (default) or "pcm" (raw 16-bit 24 kHz mono)
	};

	struct Result
	{
		std::string bytes;
		std::string contentType;
		float       seconds = 0.0f;
		std::string summary;  // for the log
	};

	[[nodiscard]] Result Speak(const Request& a_request);

	// 16-bit PCM mono WAV
	[[nodiscard]] std::string EncodeWav(const std::vector<float>& a_samples, std::uint32_t a_rate);
}
