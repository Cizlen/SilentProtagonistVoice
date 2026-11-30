#pragma once

#include "Settings.h"
#include "VoicePacks.h"

// Who is speaking. SkyrimNet registers a voice by uploading a 2-10 s reference
// sample cut from the NPC's own Skyrim voice files; we measure it (pitch,
// brightness), work out the sex, and hand back a voice_id that carries all of
// that. Because the id itself holds the profile, it survives a restart of the
// server and every NPC with the same voice type gets the same voice.
//
// Ids look like:  spv1_f_212_+08_9c3e51a2_femaleeventoned
//                 version, sex, F0 in Hz (0 = unknown), brightness x100, seed, name hint

namespace VoiceProfile
{
	struct Profile
	{
		char          sex = '?';     // 'm', 'f' or '?'
		float         f0 = 0.0f;     // median voiced pitch of the reference, Hz (0 = unknown)
		float         bright = 0.0f; // -0.3..0.3, from the reference's spectral tilt
		std::uint32_t seed = 0;      // stable per voice
		std::string   hint;          // lower-case voice name if SkyrimNet sent one ("malecommoner")
	};

	// measure an uploaded reference sample; a_hint may be empty
	[[nodiscard]] Profile FromReference(std::string_view a_audioBytes, std::string a_hint);

	// a voice name we never registered ("malecommoner", or an id from another server)
	[[nodiscard]] Profile FromName(std::string_view a_name);

	[[nodiscard]] std::string            Encode(const Profile& a_profile);
	[[nodiscard]] std::optional<Profile> Decode(std::string_view a_id);

	// Decode, else FromName
	[[nodiscard]] Profile Resolve(std::string_view a_voice);

	// What the profile becomes: a pack and a full engine configuration.
	struct Voice
	{
		std::shared_ptr<const VoicePacks::Pack> pack;
		Settings::Config                        config;
		std::string                             summary;  // for the log
	};

	// a_base: the INI settings; deterministic for a given profile
	[[nodiscard]] Voice Build(const Profile& a_profile, const Settings::Config& a_base);

	// "malecommoner" -> "malecommoner"; anything else reduced to [a-z0-9]
	[[nodiscard]] std::string CleanHint(std::string_view a_text);
}
