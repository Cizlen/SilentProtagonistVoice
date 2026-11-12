// Standalone build of the same server, for testing outside the game:
//
//   spvsn-server --voices <voices folder> [--ini <SPVSkyrimNet.ini>] [--port 7860]
//   spvsn-server --voices <dir> --say "Hello there." --voice <id|name> --out line.wav
//   spvsn-server --voices <dir> --analyze reference.wav [--hint name]

#include "PCH.h"

#include "BridgeConfig.h"
#include "Server.h"
#include "Settings.h"
#include "Synth.h"
#include "VoicePacks.h"
#include "VoiceProfile.h"

#include <iostream>

namespace
{
	std::string Arg(int argc, char** argv, std::string_view a_name, std::string a_default = {})
	{
		for (int i = 1; i + 1 < argc; ++i) {
			if (a_name == argv[i]) {
				return argv[i + 1];
			}
		}
		return a_default;
	}

	std::string Slurp(const std::string& a_path)
	{
		std::ifstream in(Utf8Path(a_path), std::ios::binary);
		return in ? std::string(std::istreambuf_iterator<char>(in), {}) : std::string{};
	}
}

int main(int argc, char** argv)
{
	Log::SetSink([](Log::Level a_level, const std::string& a_message) {
		static constexpr const char* kNames[]{ "debug", "info", "warn", "error" };
		std::cerr << "[" << kNames[static_cast<int>(a_level)] << "] " << a_message << "\n";
	});

	const auto voices = Arg(argc, argv, "--voices");
	if (voices.empty()) {
		std::cerr << "usage: spvsn-server --voices <voices folder> [--ini file] [--host 127.0.0.1] [--port 7860]\n"
		             "       spvsn-server --voices <dir> --say \"text\" --voice <id|name> --out file.wav\n"
		             "       spvsn-server --voices <dir> --analyze reference.wav [--hint name]\n";
		return 2;
	}
	VoicePacks::SetRoot(Utf8Path(voices));
	Settings::SetIniPath(Utf8Path(Arg(argc, argv, "--ini", "SPVSkyrimNet.ini")));
	Settings::Load();
	BridgeConfig::Load();
	Log::SetDebug(Settings::Snapshot().debugLog || Arg(argc, argv, "--debug") == "1");
	VoicePacks::Scan();
	Server::SetReady();

	if (const auto ref = Arg(argc, argv, "--analyze"); !ref.empty()) {
		const auto bytes = Slurp(ref);
		const auto p = VoiceProfile::FromReference(bytes, Arg(argc, argv, "--hint", ref));
		const auto v = VoiceProfile::Build(p, Settings::Snapshot());
		std::cout << VoiceProfile::Encode(p) << "\t" << p.f0 << " Hz\t" << v.summary << "\n";
		return 0;
	}

	if (const auto text = Arg(argc, argv, "--say"); !text.empty()) {
		Synth::Request req{ .text = text, .voice = Arg(argc, argv, "--voice", "malecommoner") };
		const auto     out = Synth::Speak(req);
		const auto     path = Arg(argc, argv, "--out", "line.wav");
		std::ofstream(Utf8Path(path), std::ios::binary).write(out.bytes.data(), static_cast<std::streamsize>(out.bytes.size()));
		std::cout << path << "\t" << out.seconds << " s\t" << out.summary << "\n";
		return 0;
	}

	const auto cfg = BridgeConfig::Get();
	const auto host = Arg(argc, argv, "--host", cfg.host);
	const int  port = std::stoi(Arg(argc, argv, "--port", std::to_string(cfg.port)));
	return Server::Run(host, port) ? 0 : 1;
}
