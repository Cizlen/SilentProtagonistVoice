// The SKSE side is only a host: it gives the core a log file and starts the
// server inside the game process, so there's nothing extra to launch and the
// voice packs are read through MO2's virtual Data folder.

#include "RE/Skyrim.h"
#include "SKSE/SKSE.h"

#include <spdlog/sinks/basic_file_sink.h>

#include "BridgeConfig.h"
#include "Log.h"
#include "Server.h"
#include "Settings.h"
#include "VoicePacks.h"

namespace
{
	void SetupLog()
	{
		auto dir = SKSE::log::log_directory();
		if (!dir) {
			return;
		}
		const auto path = *dir / std::format("{}.log", SKSE::PluginDeclaration::GetSingleton()->GetName());
		auto       sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path.string(), true);
		auto       log = std::make_shared<spdlog::logger>("log", std::move(sink));
		log->set_level(spdlog::level::debug);
		log->flush_on(spdlog::level::info);
		log->set_pattern("[%H:%M:%S.%e] [%l] %v");
		spdlog::set_default_logger(std::move(log));

		Log::SetSink([](Log::Level a_level, const std::string& a_message) {
			switch (a_level) {
			case Log::Level::kDebug:
				spdlog::debug("{}", a_message);
				break;
			case Log::Level::kInfo:
				spdlog::info("{}", a_message);
				break;
			case Log::Level::kWarn:
				spdlog::warn("{}", a_message);
				break;
			default:
				spdlog::error("{}", a_message);
				break;
			}
		});
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	SetupLog();
	Log::Write(Log::Level::kInfo, std::format("SPV for SkyrimNet {} loading", SKSE::PluginDeclaration::GetSingleton()->GetVersion().string()));

	Settings::Load();
	BridgeConfig::Load();
	Log::SetDebug(Settings::Snapshot().debugLog);

	const auto cfg = BridgeConfig::Get();
	if (!cfg.enabled) {
		Log::Write(Log::Level::kInfo, "Disabled in [Server] bEnabled");
		return true;
	}

	// listen right away so SkyrimNet's first health check finds us; requests
	// wait until the packs are scanned
	Server::Start(cfg.host, cfg.port);
	std::thread([] {
		VoicePacks::Scan();
		Log::Write(Log::Level::kInfo, std::format("{} voice packs ready", VoicePacks::Names().size()));
		Server::SetReady();
	}).detach();
	return true;
}
