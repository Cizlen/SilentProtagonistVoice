#pragma once

#include <format>
#include <functional>
#include <string>

// A tiny logging front end for the core library. The host (the SKSE plugin or
// the standalone server) installs a sink; the engine code keeps calling
// logger::info(...) / logger::warn(...) exactly as it did in SPV.

namespace Log
{
	enum class Level
	{
		kDebug,
		kInfo,
		kWarn,
		kError
	};

	using Sink = std::function<void(Level, const std::string&)>;

	void SetSink(Sink a_sink);
	void Write(Level a_level, const std::string& a_message);

	// bDebugLog in the INI
	void SetDebug(bool a_on);
	[[nodiscard]] bool Debug();
}

namespace logger
{
	template <class... Args>
	void debug(std::format_string<Args...> a_fmt, Args&&... a_args)
	{
		if (Log::Debug()) {
			Log::Write(Log::Level::kDebug, std::format(a_fmt, std::forward<Args>(a_args)...));
		}
	}

	template <class... Args>
	void info(std::format_string<Args...> a_fmt, Args&&... a_args)
	{
		Log::Write(Log::Level::kInfo, std::format(a_fmt, std::forward<Args>(a_args)...));
	}

	template <class... Args>
	void warn(std::format_string<Args...> a_fmt, Args&&... a_args)
	{
		Log::Write(Log::Level::kWarn, std::format(a_fmt, std::forward<Args>(a_args)...));
	}

	template <class... Args>
	void error(std::format_string<Args...> a_fmt, Args&&... a_args)
	{
		Log::Write(Log::Level::kError, std::format(a_fmt, std::forward<Args>(a_args)...));
	}
}
