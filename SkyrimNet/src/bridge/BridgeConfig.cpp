#include "PCH.h"

#include "BridgeConfig.h"

#include "Settings.h"

#include <SimpleIni.h>

namespace BridgeConfig
{
	namespace
	{
		std::mutex g_lock;
		Config     g_config;

		float ReadF(CSimpleIniA& a_ini, const char* a_sec, const char* a_key, float a_def, float a_min, float a_max, bool& a_missing)
		{
			if (!a_ini.GetValue(a_sec, a_key)) {
				a_missing = true;
				a_ini.SetValue(a_sec, a_key, std::format("{}", std::round(a_def * 1000.0f) / 1000.0f).c_str());
				return a_def;
			}
			return std::clamp(static_cast<float>(a_ini.GetDoubleValue(a_sec, a_key, a_def)), a_min, a_max);
		}

		int ReadI(CSimpleIniA& a_ini, const char* a_sec, const char* a_key, int a_def, int a_min, int a_max, bool& a_missing)
		{
			if (!a_ini.GetValue(a_sec, a_key)) {
				a_missing = true;
				a_ini.SetLongValue(a_sec, a_key, a_def);
				return a_def;
			}
			return std::clamp(static_cast<int>(a_ini.GetLongValue(a_sec, a_key, a_def)), a_min, a_max);
		}

		bool ReadB(CSimpleIniA& a_ini, const char* a_sec, const char* a_key, bool a_def, bool& a_missing)
		{
			if (!a_ini.GetValue(a_sec, a_key)) {
				a_missing = true;
				a_ini.SetBoolValue(a_sec, a_key, a_def);
				return a_def;
			}
			return a_ini.GetBoolValue(a_sec, a_key, a_def);
		}

		std::string ReadS(CSimpleIniA& a_ini, const char* a_sec, const char* a_key, const std::string& a_def, bool& a_missing)
		{
			if (!a_ini.GetValue(a_sec, a_key)) {
				a_missing = true;
				a_ini.SetValue(a_sec, a_key, a_def.c_str());
				return a_def;
			}
			return a_ini.GetValue(a_sec, a_key, a_def.c_str());
		}
	}

	Config Get()
	{
		std::scoped_lock lock{ g_lock };
		return g_config;
	}

	void Load()
	{
		CSimpleIniA ini;
		ini.SetUnicode();
		const auto path = Settings::IniPath();
		ini.LoadFile(path.string().c_str());  // a missing file just means defaults

		const Config d{};
		Config       c;
		bool         missing = false;

		c.enabled = ReadB(ini, "Server", "bEnabled", d.enabled, missing);
		c.host = ReadS(ini, "Server", "sHost", d.host, missing);
		c.port = ReadI(ini, "Server", "iPort", d.port, 1, 65535, missing);

		c.readingSpeed = ReadF(ini, "NPC", "fReadingSpeed", d.readingSpeed, 0.0f, 20.0f, missing);
		c.maxPadSeconds = ReadF(ini, "NPC", "fMaxPadSeconds", d.maxPadSeconds, 0.0f, 30.0f, missing);
		c.maxLineSeconds = ReadF(ini, "NPC", "fMaxLineSeconds", d.maxLineSeconds, 2.0f, 60.0f, missing);
		c.pitchFollow = ReadF(ini, "NPC", "fPitchFollow", d.pitchFollow, 0.0f, 1.0f, missing);
		c.variety = ReadF(ini, "NPC", "fVariety", d.variety, 0.0f, 3.0f, missing);
		c.guessMood = ReadB(ini, "NPC", "bGuessMood", d.guessMood, missing);
		c.useAudioTags = ReadB(ini, "NPC", "bUseAudioTags", d.useAudioTags, missing);
		c.ownMode = ReadB(ini, "NPC", "bOwnMode", d.ownMode, missing);
		c.realVoicesOnly = ReadB(ini, "NPC", "bRealVoicesOnly", d.realVoicesOnly, missing);
		c.packsMale = ReadS(ini, "NPC", "sPacksMale", d.packsMale, missing);
		c.packsFemale = ReadS(ini, "NPC", "sPacksFemale", d.packsFemale, missing);
		c.sampleRate = ReadI(ini, "NPC", "iSampleRate", d.sampleRate, 16000, 48000, missing);

		c.playerVoice = ReadS(ini, "Player", "sVoice", d.playerVoice, missing);
		c.playerPackMale = ReadS(ini, "Player", "sPackMale", d.playerPackMale, missing);
		c.playerPackFemale = ReadS(ini, "Player", "sPackFemale", d.playerPackFemale, missing);

		if (missing) {
			std::error_code ec;
			std::filesystem::create_directories(path.parent_path(), ec);
			if (ini.SaveFile(path.string().c_str()) < 0) {
				logger::warn("Could not add the bridge defaults to {}", path.string());
			}
		}

		std::scoped_lock lock{ g_lock };
		g_config = std::move(c);
	}
}
