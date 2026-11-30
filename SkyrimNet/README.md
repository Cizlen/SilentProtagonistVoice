# SPV for SkyrimNet

Gives every SkyrimNet NPC a wordless, emotion-aware "babble" voice built with the
[Silent Protagonist Voice](../README.md) engine, in place of AI
text-to-speech. Subtitles stay on screen; the NPC hums and murmurs each sentence in a
voice that fits their own Skyrim voice.

It is a separate SKSE plugin. SilentProtagonistVoice keeps voicing your own dialogue
choices; this plugin only answers SkyrimNet.

## How it works

SkyrimNet has an **OpenAI-compatible** TTS option. With it, SkyrimNet:

1. **Registers each voice**: it cuts a 2-10 s sample from that voice type's own Skyrim
   voice files and uploads it (`POST /v1/audio/voices`, `ref_audio` + `ref_text`).
2. **Asks for each sentence** once the sentence is complete
   (`POST /v1/audio/speech`; `process_on_sentence_boundary` in `OpenAICompatibleTTS.yaml`),
   then plays the returned audio on the NPC with its own 3D sound, subtitles and lip sync.

This plugin runs that server inside the game (127.0.0.1:7860 by default):

* **Voice choice.** The reference sample is measured: its median pitch gives the sex
  (below ~162 Hz male) and how deep or high the NPC sits within it, and its spectral
  tilt nudges the brightness. If the voice name reaches us (`maleorc`,
  `femaleelfhaughty`...), keywords add small character offsets (old, orc, khajiit,
  haughty, drunk...). A seed from the sample adds a little stable randomness, then
  one pack of that sex is picked. All of it is encoded in the returned `voice_id`
  (`spv1_m_138_-15_5a3520e4_...`), so the same voice type always sounds the same,
  even after a restart.
* **Mood.** SkyrimNet's audio tags (`[emotion-anger]`, `[sfx-sigh]`,
  `[style-whispering]`, `[prosody-speed_slow]`...) are read if it sends them;
  otherwise a small keyword list guesses the mood ("by the gods" = surprise,
  "how dare" = anger...). The mood drives SPV's reactions, lead-ins and prosody.
* **Reading time.** Babble is shorter than speech, and SkyrimNet shows the subtitle
  while the audio plays, so each sentence is padded with silence up to
  `fReadingSpeed` words per second.

## Requirements

* SkyrimNet with the OpenAI-compatible TTS option (tested against 1.1.1's API).
* **Silent Protagonist Voice**, for its voice packs
  (`Data\Sound\FX\SilentProtagonistVoice\voices`). Every pack there is used;
  `sPacksMale` / `sPacksFemale` in the INI narrow the choice.
* SKSE, Address Library. One DLL for SE 1.5.97 and AE.

## Install

1. Install the zip with MO2 and enable it.
2. In SkyrimNet's Web UI (or the YAML files in `SKSE\Plugins\SkyrimNet\config`):
   * TTS engine: **OpenAI-compatible** (`tts.engine: openai_compatible` in `SkyrimNet.yaml`)
   * OpenAI-compatible endpoint: `http://127.0.0.1:7860`, profile **self-hosted**
   * Optional, `enable_higgs_tags: false` in `OpenAICompatibleTTS.yaml`: SkyrimNet then
     stops asking the LLM to write audio tags, which keeps prompts shorter for local
     models. The keyword mood guess still works.

The log is `Documents\My Games\Skyrim Special Edition\SKSE\SPVSkyrimNet.log`. Each
registration and sentence is one line (voice, pack, settings, mood, render time).

## Settings

`SKSE\Plugins\SPVSkyrimNet.ini`: `[Server]` and `[NPC]` belong to the bridge; the
other sections are SPV's own keys (`[Voice]`, `[Character]`, `[Emotion]`, `[Babble]`,
`[Vocalize]`...), applied to every NPC before their personal offsets.

**Babble or Vocalize:** NPCs use the playback mode you picked in SilentProtagonistVoice (its menu, or
`SilentProtagonistVoice.ini` `[Voice] iMode`), read again every few seconds, so changing it there changes SkyrimNet's
NPCs too. To give NPCs a different mode from your character, set `[NPC] bOwnMode = true` here and pick it with this
file's `[Voice] iMode` (0 auto, 1 babble, 2 phrase, 3 vocalize). That is also what's used if SilentProtagonistVoice.ini
can't be found.

## Building

```
xmake f -p windows -a x64 -m releasedbg
xmake build
```

Targets:

* `spvcore`: the SPV engine (copied from SilentProtagonistVoice, made per-voice
  configurable) and the bridge. No CommonLib, so it also runs outside the game.
* `SPVSkyrimNet`: the SKSE plugin, a thin host that starts the server.
* `spvsn-server`: the same server as a console program for testing:

```
spvsn-server --voices "<...>\Sound\FX\SilentProtagonistVoice\voices" --port 7861
spvsn-server --voices <dir> --say "Well met." --voice femaleeventoned --out line.wav
spvsn-server --voices <dir> --analyze reference.wav
```

CommonLibSSE-NG comes from `lib/commonlibsse-ng` if present, otherwise the copy in
`../SilentProtagonistVoice/lib` or `../SpellBlockHit/lib`.
