#pragma once

// Precompiled header for the core library (SPV engine + SkyrimNet bridge).
// No CommonLib here: the core also builds into a standalone test server, and
// the HTTP server needs <winsock2.h>, which does not mix with the engine
// headers. The SKSE plugin is a thin shell that links this library.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <map>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Log.h"

using namespace std::literals;

#ifndef MOD_NAME
#	define MOD_NAME "SPV for SkyrimNet"
#endif

// UTF-8 text -> filesystem path (std::filesystem::u8path is deprecated in C++20)
inline std::filesystem::path Utf8Path(std::string_view a_text)
{
	return std::filesystem::path(std::u8string(a_text.begin(), a_text.end()));
}
