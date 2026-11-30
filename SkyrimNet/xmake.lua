set_xmakever("3.0.0")

-- CommonLibSSE-NG: this project's own submodule if present, otherwise the parent repo's (this folder lives
-- in SilentProtagonistVoice/SkyrimNet), or the copy checked out next door in ../SilentProtagonistVoice or ../SpellBlockHit.
local clib = "lib/commonlibsse-ng"
for _, candidate in ipairs({ "lib/commonlibsse-ng", "../lib/commonlibsse-ng", "../SilentProtagonistVoice/lib/commonlibsse-ng", "../SpellBlockHit/lib/commonlibsse-ng" }) do
    if os.isfile(path.join(os.scriptdir(), candidate, "xmake.lua")) then
        clib = candidate
        break
    end
end

set_config("skyrim_vr", false)
includes(clib)

set_project("SPVSkyrimNet")
set_version("0.3.0")
set_license("GPL-3.0")
set_languages("c++23")
set_warnings("allextra")

add_rules("mode.debug", "mode.releasedbg")

-- simpleini / nlohmann_json at CommonLib's versions, so there is one copy of each
add_requires("simpleini v4.25", "nlohmann_json v3.12.0")
-- v0.14: multipart parts (files and text fields) all land in Request::files
add_requires("cpp-httplib v0.14.3", { configs = { ssl = false, zlib = false, brotli = false } })

local cxxflags = { "cl::/utf-8", "cl::/Zc:preprocessor", "cl::/wd4100", "cl::/wd4324", "cl::/bigobj" }
local defines = { "NOMINMAX", "WIN32_LEAN_AND_MEAN", "_WIN32_WINNT=0x0A00", "MOD_NAME=\"SPV for SkyrimNet\"" }

-- The SPV voice engine + the SkyrimNet bridge. No CommonLib: it also builds the
-- standalone test server, and the HTTP server's <winsock2.h> must not meet the
-- engine headers.
target("spvcore")
    set_kind("static")
    add_packages("simpleini", "nlohmann_json", "cpp-httplib", { public = true })
    add_files("src/Log.cpp", "src/engine/*.cpp", "src/bridge/*.cpp")
    add_headerfiles("src/**.h", "include/**.h")
    add_includedirs("include", "src/engine", "src/bridge", { public = true })
    set_pcxxheader("include/PCH.h")
    add_defines(defines)
    add_cxxflags(cxxflags)
    add_syslinks("ws2_32", { public = true })

-- the SKSE plugin: starts the server inside the game
target("SPVSkyrimNet")
    add_rules("commonlibsse-ng.plugin", {
        name = "SPVSkyrimNet",
        author = "Cizlen",
        description = "Silent Protagonist Voice babble for SkyrimNet NPCs (a local OpenAI-compatible TTS server)"
    })
    add_deps("spvcore")
    add_files("src/plugin/main.cpp")
    add_defines(defines)
    add_cxxflags(cxxflags)
    add_installfiles("dist/(**)")

-- the same server as a console program, for testing without the game
target("spvsn-server")
    set_kind("binary")
    add_deps("spvcore")
    add_files("standalone/main.cpp")
    set_pcxxheader("include/PCH.h")
    add_defines(defines)
    add_cxxflags(cxxflags)
