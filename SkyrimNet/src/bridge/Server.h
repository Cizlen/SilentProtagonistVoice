#pragma once

// A local OpenAI-compatible speech server for SkyrimNet's "OpenAI-compatible"
// TTS option:
//   GET  /health, /v1/models           health checks
//   POST /v1/audio/voices              register a reference sample -> {"voice_id": ...}
//   GET  /v1/audio/voices              the voices registered since start
//   POST /v1/audio/speech              text + voice -> WAV
// It listens on 127.0.0.1 only.

namespace Server
{
	// Starts listening on a background thread. Returns false if the port is taken.
	bool Start(const std::string& a_host, int a_port);

	// Blocks (standalone server).
	bool Run(const std::string& a_host, int a_port);

	// voice packs are scanned on another thread; requests wait for this
	void SetReady();
}
