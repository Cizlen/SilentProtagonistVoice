#include "PCH.h"

namespace Log
{
	namespace
	{
		std::mutex        g_lock;
		Sink              g_sink;
		std::atomic<bool> g_debug{ false };
	}

	void SetSink(Sink a_sink)
	{
		std::scoped_lock lock{ g_lock };
		g_sink = std::move(a_sink);
	}

	void Write(Level a_level, const std::string& a_message)
	{
		std::scoped_lock lock{ g_lock };
		if (g_sink) {
			g_sink(a_level, a_message);
		}
	}

	void SetDebug(bool a_on) { g_debug = a_on; }
	bool Debug() { return g_debug; }
}
