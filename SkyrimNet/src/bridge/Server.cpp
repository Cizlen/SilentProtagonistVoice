#include "PCH.h"

#include "Server.h"

#include "Synth.h"
#include "VoicePacks.h"
#include "VoiceProfile.h"

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#include <httplib.h>
#include <nlohmann/json.hpp>

namespace Server
{
	namespace
	{
		using json = nlohmann::json;

		std::mutex              g_readyLock;
		std::condition_variable g_readyCv;
		bool                    g_ready = false;

		std::mutex                                   g_voicesLock;
		std::map<std::string, VoiceProfile::Profile> g_voices;  // registered this session

		// never destroyed: a running listener torn down by static destructors at
		// game exit is a crash we don't need
		httplib::Server* g_server = nullptr;

		void WaitReady()
		{
			std::unique_lock lock{ g_readyLock };
			g_readyCv.wait_for(lock, 15s, [] { return g_ready; });
		}

		void Json(httplib::Response& a_res, const json& a_body, int a_status = 200)
		{
			a_res.status = a_status;
			a_res.set_content(a_body.dump(), "application/json");
		}

		void Fail(httplib::Response& a_res, int a_status, const std::string& a_message)
		{
			logger::warn("HTTP {}: {}", a_status, a_message);
			Json(a_res, { { "error", { { "message", a_message }, { "type", "invalid_request_error" } } } }, a_status);
		}

		std::string Base64Decode(std::string_view a_in)
		{
			static constexpr std::string_view kChars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
			if (const auto comma = a_in.find(','); a_in.starts_with("data:") && comma != std::string_view::npos) {
				a_in.remove_prefix(comma + 1);  // data:audio/wav;base64,....
			}
			std::string   out;
			std::uint32_t buf = 0;
			int           bits = 0;
			for (char c : a_in) {
				if (c == '=') {
					break;
				}
				const auto pos = kChars.find(c == '-' ? '+' : c == '_' ? '/' : c);
				if (pos == std::string_view::npos) {
					continue;  // whitespace, line breaks
				}
				buf = (buf << 6) | static_cast<std::uint32_t>(pos);
				bits += 6;
				if (bits >= 8) {
					bits -= 8;
					out += static_cast<char>((buf >> bits) & 0xFF);
				}
			}
			return out;
		}

		std::string ReadFile(const std::string& a_path)
		{
			std::ifstream in(Utf8Path(a_path), std::ios::binary);
			return in ? std::string(std::istreambuf_iterator<char>(in), {}) : std::string{};
		}

		std::string Remember(const VoiceProfile::Profile& a_profile)
		{
			const auto id = VoiceProfile::Encode(a_profile);
			std::scoped_lock lock{ g_voicesLock };
			g_voices[id] = a_profile;
			return id;
		}

		void HandleRegister(const httplib::Request& a_req, httplib::Response& a_res)
		{
			WaitReady();
			std::string audio;
			std::string hint;
			std::string fields;

			if (a_req.is_multipart_form_data()) {
				for (const auto& [name, part] : a_req.files) {
					// short text fields are logged with their value (SkyrimNet sends ref_text and title)
					const bool text = part.filename.empty() && part.content.size() <= 80;
					fields += std::format("{}{}({}{})", fields.empty() ? "" : ", ", name,
						text ? "'" + part.content + "'" : std::format("{}B", part.content.size()),
						part.filename.empty() ? "" : ", file " + part.filename);
					if (name == "ref_audio" || name == "audio" || name == "file" || name == "speaker_wav" ||
						(!part.filename.empty() && audio.empty())) {
						audio = part.content;
						if (hint.empty() && !part.filename.empty()) {
							hint = part.filename;
						}
					} else if ((name == "name" || name == "title" || name == "voice" || name == "voice_name" || name == "speaker" ||
								   name == "voice_id") &&
							   !part.content.empty()) {
						hint = part.content;  // a name field (SkyrimNet: "title") beats the hashed file name
					}
				}
			} else {
				json body = json::parse(a_req.body, nullptr, false);
				if (body.is_discarded() || !body.is_object()) {
					return Fail(a_res, 400, "expected multipart form-data or a JSON object");
				}
				for (auto it = body.begin(); it != body.end(); ++it) {
					fields += std::format("{}{}", fields.empty() ? "" : ", ", it.key());
				}
				for (const char* key : { "ref_audio", "audio", "speaker_wav", "file" }) {
					if (body.contains(key) && body[key].is_string() && audio.empty()) {
						const auto& v = body[key].get_ref<const std::string&>();
						audio = (v.size() < 1024 && std::filesystem::exists(Utf8Path(v))) ? ReadFile(v) : Base64Decode(v);
					}
				}
				for (const char* key : { "path", "ref_audio_path", "audio_path" }) {
					if (body.contains(key) && body[key].is_string() && audio.empty()) {
						audio = ReadFile(body[key].get<std::string>());
					}
				}
				for (const char* key : { "name", "title", "voice", "voice_name", "speaker", "voice_id" }) {
					if (body.contains(key) && body[key].is_string() && hint.empty()) {
						hint = body[key].get<std::string>();
					}
				}
			}

			const auto profile = audio.empty() ? VoiceProfile::FromName(hint.empty() ? "unknown" : hint)
			                                   : VoiceProfile::FromReference(audio, hint);
			const auto id = Remember(profile);
			logger::info("Registered voice {} (fields: {}; reference {} bytes, pitch {:.0f} Hz)", id, fields, audio.size(), profile.f0);
			Json(a_res, { { "voice_id", id }, { "id", id }, { "name", profile.hint.empty() ? id : profile.hint } });
		}

		void HandleSpeech(const httplib::Request& a_req, httplib::Response& a_res)
		{
			WaitReady();
			const auto started = std::chrono::steady_clock::now();
			json       body = json::parse(a_req.body, nullptr, false);
			if (body.is_discarded() || !body.is_object()) {
				return Fail(a_res, 400, "expected a JSON body");
			}

			Synth::Request req;
			for (const char* key : { "input", "text", "prompt" }) {
				if (body.contains(key) && body[key].is_string()) {
					req.text = body[key].get<std::string>();
					break;
				}
			}
			for (const char* key : { "voice", "voice_id", "speaker" }) {
				if (body.contains(key) && body[key].is_string()) {
					req.voice = body[key].get<std::string>();
					break;
				}
				if (body.contains(key) && body[key].is_object() && body[key].contains("id")) {
					req.voice = body[key]["id"].get<std::string>();  // newer OpenAI shape: {"voice": {"id": ...}}
					break;
				}
			}
			if (body.contains("speed") && body["speed"].is_number()) {
				req.speed = body["speed"].get<float>();
			}
			if (body.contains("response_format") && body["response_format"].is_string()) {
				req.format = body["response_format"].get<std::string>();
			}

			if (Log::Debug()) {
				std::string keys;
				for (auto it = body.begin(); it != body.end(); ++it) {
					keys += std::format("{}{}", keys.empty() ? "" : ", ", it.key());
				}
				logger::debug("speech request keys: {}", keys);
			}

			const auto out = Synth::Speak(req);
			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
			logger::info("Speech {:.2f}s in {} ms, voice {}: \"{}\" -> {}", out.seconds, ms, req.voice, req.text, out.summary);
			a_res.status = 200;
			a_res.set_content(out.bytes, out.contentType);
		}

		void HandleListVoices(const httplib::Request&, httplib::Response& a_res)
		{
			json list = json::array();
			json ids = json::array();
			{
				std::scoped_lock lock{ g_voicesLock };
				for (const auto& [id, p] : g_voices) {
					list.push_back({ { "voice_id", id }, { "id", id }, { "name", p.hint.empty() ? id : p.hint } });
					ids.push_back(id);
				}
			}
			Json(a_res, { { "voices", list }, { "data", list }, { "ids", ids } });
		}

		void Health(const httplib::Request&, httplib::Response& a_res)
		{
			Json(a_res, { { "status", "ok" }, { "server", MOD_NAME }, { "voice_packs", VoicePacks::Names().size() } });
		}

		httplib::Server& Make()
		{
			if (g_server) {
				return *g_server;
			}
			g_server = new httplib::Server();
			auto& s = *g_server;

			s.Get("/", Health);
			s.Get("/health", Health);
			s.Get("/v1/health", Health);
			s.Get("/v1/models", [](const httplib::Request&, httplib::Response& a_res) {
				Json(a_res, { { "object", "list" }, { "data", json::array({ { { "id", "spv" }, { "object", "model" }, { "owned_by", "local" } } }) } });
			});
			s.Post("/v1/audio/voices", HandleRegister);
			s.Get("/v1/audio/voices", HandleListVoices);
			s.Delete(R"(/v1/audio/voices/(.+))", [](const httplib::Request& a_req, httplib::Response& a_res) {
				std::scoped_lock lock{ g_voicesLock };
				g_voices.erase(a_req.matches[1].str());
				Json(a_res, { { "deleted", true } });
			});
			s.Post("/v1/audio/speech", HandleSpeech);
			s.Post("/audio/speech", HandleSpeech);

			s.set_exception_handler([](const httplib::Request& a_req, httplib::Response& a_res, std::exception_ptr a_ep) {
				std::string what = "unknown error";
				try {
					std::rethrow_exception(a_ep);
				} catch (const std::exception& e) {
					what = e.what();
				} catch (...) {
				}
				Fail(a_res, 500, std::format("{} {}: {}", a_req.method, a_req.path, what));
			});
			s.set_logger([](const httplib::Request& a_req, const httplib::Response& a_res) {
				if (a_res.status >= 400 && a_res.status != 500) {
					logger::warn("{} {} -> {}", a_req.method, a_req.path, a_res.status);
				}
			});
			return s;
		}
	}

	void SetReady()
	{
		{
			std::scoped_lock lock{ g_readyLock };
			g_ready = true;
		}
		g_readyCv.notify_all();
	}

	bool Start(const std::string& a_host, int a_port)
	{
		auto& s = Make();
		if (!s.bind_to_port(a_host, a_port)) {
			logger::error("Could not listen on {}:{} (is another TTS server using it?)", a_host, a_port);
			return false;
		}
		std::thread([&s, a_host, a_port] {
			logger::info("Listening on http://{}:{}", a_host, a_port);
			s.listen_after_bind();
		}).detach();
		return true;
	}

	bool Run(const std::string& a_host, int a_port)
	{
		auto& s = Make();
		logger::info("Listening on http://{}:{}", a_host, a_port);
		return s.listen(a_host, a_port);
	}
}
