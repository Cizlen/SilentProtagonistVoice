#include "PCH.h"

#include "UI.h"

#include "AudioUtilBridge.h"
#include "Emotion.h"
#include "Settings.h"
#include "Speech.h"
#include "VoicePacks.h"
#include "XAudioOut.h"

// must come after CommonLib (PCH): it includes <windows.h>
#include "SKSEMenuFramework.h"

namespace UI
{
	namespace
	{
		namespace ImGui = ImGuiMCP;
		using Settings::Race;

		bool        g_dirty = false;
		char        g_previewText[256] = "Have you heard any news from the war? I hear the Stormcloaks are winning.";
		int         g_previewEmotion = 0;  // 0 = from the text's tags, else Emotion::Type
		float       g_previewStrength = 0.7f;
		int         g_previewRace = -1;    // "Speak as": -1 = your character's race
		int         g_previewSex = -1;     // -1 = your character's, 0 male, 1 female
		int         g_editRace = -1;       // the race the Races tab is editing (-1 = yours)
		std::string g_status;

		const ImGui::ImVec4 kGrey{ 0.62f, 0.62f, 0.62f, 1.0f };
		const ImGui::ImVec4 kWarn{ 1.0f, 0.65f, 0.3f, 1.0f };
		const ImGui::ImVec4 kAccent{ 0.85f, 0.72f, 0.45f, 1.0f };  // a warm parchment gold

		// a wrapped, dimmed explanation under the control above it
		void Desc(const char* a_text)
		{
			ImGui::PushStyleColor(ImGui::ImGuiCol_Text, kGrey);
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextUnformatted(a_text);
			ImGui::PopTextWrapPos();
			ImGui::PopStyleColor();
			ImGui::Spacing();
		}

		void Warn(const char* a_text)
		{
			ImGui::PushStyleColor(ImGui::ImGuiCol_Text, kWarn);
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextUnformatted(a_text);
			ImGui::PopTextWrapPos();
			ImGui::PopStyleColor();
		}

		// "SuddenDiceMale_AS049690" -> "SuddenDice AS049690 (male)" style labels are left to
		// the pack's description; the combo shows folder names, which is what the INI holds.
		bool PackCombo(const char* a_label, std::string& a_value, const std::vector<std::string>& a_names, const char* a_emptyLabel = nullptr,
			const char* a_sex = nullptr)
		{
			bool        changed = false;
			const char* shown = a_value.empty() ? (a_emptyLabel ? a_emptyLabel : "(none)") : a_value.c_str();
			if (ImGui::BeginCombo(a_label, shown)) {
				if (a_emptyLabel && ImGui::Selectable(a_emptyLabel, a_value.empty())) {
					a_value.clear();
					changed = true;
				}
				for (const auto& n : a_names) {
					if (a_sex) {
						if (const auto p = VoicePacks::Find(n); p && p->sex != "any" && p->sex != a_sex) {
							continue;
						}
					}
					if (ImGui::Selectable(n.c_str(), n == a_value)) {
						a_value = n;
						changed = true;
					}
					if (const auto p = VoicePacks::Find(n); p && !p->description.empty() && ImGui::IsItemHovered()) {
						ImGui::SetTooltip("%s", p->description.c_str());
					}
				}
				ImGui::EndCombo();
			}
			return changed;
		}

		void PackDetails(const std::string& a_name)
		{
			const auto pack = VoicePacks::Find(a_name);
			if (!pack) {
				ImGui::TextDisabled("  '%s' not found", a_name.c_str());
				return;
			}
			using C = VoicePacks::Category;
			ImGui::TextDisabled("  %zu short, %zu medium, %zu long, %zu question, %zu exclaim, %zu emotion, %zu syllables",
				pack->Count(C::kShort), pack->Count(C::kMedium), pack->Count(C::kLong), pack->Count(C::kQuestion),
				pack->Count(C::kExclaim), pack->EmotionClipCount(), pack->Count(C::kSyllables));
		}

		Emotion::Mood PreviewMood()
		{
			if (g_previewEmotion <= 0) {
				return Emotion::FromTags(g_previewText).value_or(Emotion::Mood{});
			}
			return Emotion::Mood{ static_cast<Emotion::Type>(g_previewEmotion), g_previewStrength, "preview" };
		}

		void Preview()
		{
			if (!Speech::PreviewNow(g_previewText, PreviewMood())) {
				g_status = XAudioOut::Available() ? "Nothing to say (no voice pack, or the line is silent)" :
				                                    "Preview needs XAudio2 (Windows 10/11)";
			}
		}

		void PreviewButtons(const char* a_id)
		{
			ImGui::PushID(a_id);
			if (ImGui::Button("Preview")) {
				Preview();
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Plays right now, with the menu open, as the voice chosen under \"Speak as\". Sound only, no mouth.");
			}
			ImGui::SameLine();
			if (ImGui::Button("Speak in game")) {
				Speech::Say(g_previewText, PreviewMood(), nullptr);
				g_status = "Queued: close the menu to hear it with the mouth moving (third person), in your own character's voice";
			}
			ImGui::PopID();
		}

		const char* SexName(bool a_female) { return a_female ? "female" : "male"; }

		// one line under the title: who is speaking and with which pack
		void WhoIsSpeaking(const Settings::Config& a_c)
		{
			const auto choice = VoicePacks::CurrentChoice();
			const bool preview = g_previewRace >= 0 || g_previewSex >= 0;
			ImGui::TextColored(kAccent, "%s %s %s", preview ? "Speaking as:" : "Your character:",
				Settings::kRaceNames[static_cast<int>(choice.race)], SexName(choice.female));
			ImGui::SameLine();
			if (choice.pack.empty()) {
				ImGui::TextColored(kWarn, "- no voice pack found");
				return;
			}
			ImGui::TextDisabled("- %s (%s)", choice.pack.c_str(),
				!a_c.raceVoices ? "your default voice" : choice.fromRace ? "race voice" : "default voice, shaped by race");
		}

		// ---------------------------------------------------------------------------- try it

		void TryIt(const Settings::Config& a_c)
		{
			ImGui::SeparatorText("Try it");
			ImGui::InputText("Line", g_previewText, sizeof(g_previewText));
			const char* emotions[] = { "From the text", "Anger", "Disgust", "Fear", "Sad", "Happy", "Surprise", "Puzzled" };
			ImGui::Combo("Mood", &g_previewEmotion, emotions, 8);
			if (g_previewEmotion > 0) {
				ImGui::SliderFloat("Mood strength", &g_previewStrength, 0.1f, 1.0f, "%.2f");
			}

			// "Speak as": any race and sex, for trying voices without changing characters
			std::array<const char*, Settings::kRaceCount + 1> races{};
			races[0] = "My character's race";
			for (int i = 0; i < Settings::kRaceCount; ++i) {
				races[i + 1] = Settings::kRaceNames[i];
			}
			int raceItem = g_previewRace + 1;
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.4f);
			bool asChanged = ImGui::Combo("##speakasrace", &raceItem, races.data(), static_cast<int>(races.size()));
			ImGui::SameLine();
			const char* sexes[] = { "My character's sex", "Male", "Female" };
			int         sexItem = g_previewSex + 1;
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
			asChanged |= ImGui::Combo("Speak as", &sexItem, sexes, 3);
			if (asChanged) {
				g_previewRace = raceItem - 1;
				g_previewSex = sexItem - 1;
				VoicePacks::SetPreviewAs(g_previewRace, g_previewSex);
			}
			if (!a_c.raceVoices && g_previewRace >= 0) {
				Desc("Race voices are off (Voice tab), so every race sounds the same.");
			}

			PreviewButtons("top");
			if (const auto last = Speech::LastSummary(); !last.empty()) {
				ImGui::PushStyleColor(ImGui::ImGuiCol_Text, kGrey);
				ImGui::TextWrapped("Last line: %s", last.c_str());
				ImGui::PopStyleColor();
			}
			if (!g_status.empty()) {
				ImGui::TextDisabled("%s", g_status.c_str());
			}
		}

		// ---------------------------------------------------------------------------- tabs

		bool VoiceTab(Settings::Config& c, const std::vector<std::string>& a_names)
		{
			bool changed = false;
			changed |= ImGui::Checkbox("Enabled", &c.enabled);

			// Vocalize first: it is the mode this mod is built around now
			ImGui::SeparatorText("Style");
			constexpr std::array<Settings::Mode, 4> order{ Settings::Mode::kVocalize, Settings::Mode::kPhrase, Settings::Mode::kAuto,
				Settings::Mode::kBabble };
			const char* labels[] = { "Vocalize (recommended)", "Phrase", "Auto", "Babble (classic)" };
			int         item = static_cast<int>(std::ranges::find(order, c.mode) - order.begin());
			if (ImGui::Combo("Mode", &item, labels, 4)) {
				c.mode = order[item];
				changed = true;
			}
			Desc("Vocalize: one whole sound per sentence, played to its end, with a pause between sentences - the way a silent "
				 "hero answers. Phrase: one recorded clip for the line, picked by length. Auto: phrase for short lines, babble "
				 "for longer ones. Babble: the original style, a string of short syllables. A pack's voice.ini can force one.");

			ImGui::SeparatorText("Whose voice");
			changed |= ImGui::Checkbox("Race voices", &c.raceVoices);
			Desc("Your character's race picks the voice pack and shapes it: Orcs get a bigger, rougher throat, Khajiit and "
				 "Argonians more breath, Altmer a brighter, more measured voice. Each race's pack and shaping is in the Races tab. "
				 "Off: everyone uses the default voices below, unshaped.");
			changed |= PackCombo("Default male voice", c.packMale, a_names, nullptr, "male");
			PackDetails(c.packMale);
			changed |= PackCombo("Default female voice", c.packFemale, a_names, nullptr, "female");
			PackDetails(c.packFemale);
			Desc(c.raceVoices ? "Used by races without a pack of their own (Nords and Imperials by default, and modded races)." :
			                    "The voice for every male and female character.");

			ImGui::SeparatorText("Sound");
			changed |= ImGui::SliderFloat("Volume", &c.volume, 0.0f, 1.0f, "%.2f");
			changed |= ImGui::Checkbox("Scale with the game's Voice volume slider", &c.followVoiceSlider);
			changed |= ImGui::SliderFloat("Pitch", &c.pitch, 0.6f, 1.6f, "%.2f");
			Desc("Raises or lowers the whole voice. In processed and engine playback this also speeds it up or slows it down slightly, like a tape.");
			changed |= ImGui::SliderFloat("Pitch variation", &c.pitchVariation, 0.0f, 0.3f, "%.2f");
			Desc("How much each sound's pitch wanders at random. 0 sounds robotic, around 0.06 sounds natural, high values sound sing-song.");
			changed |= ImGui::Checkbox("Intonation", &c.intonation);
			Desc("Questions rise at the end, statements settle down, exclamations push up, \"...\" trails off.");

			ImGui::SeparatorText("Conversation");
			changed |= ImGui::Checkbox("NPC waits for my character to finish", &c.waitForPlayer);
			Desc("On: your character's line plays first and the NPC answers after it, like older silent-protagonist RPGs. "
				 "Off: the NPC answers at once and your character's voice plays over them.");
			changed |= ImGui::Checkbox("Click to skip", &c.allowSkip);
			Desc("Clicking while your character is talking jumps straight to the NPC's reply.");
			changed |= ImGui::SliderFloat("Longest line (s)", &c.maxLineSeconds, 1.0f, 15.0f, "%.1f");
			Desc("Hard limit for one line. Very long dialogue options are squeezed to fit.");
			changed |= ImGui::SliderFloat("Pause before reply (s)", &c.responseDelay, 0.0f, 1.0f, "%.2f");
			Desc("A breath of silence between your character finishing and the NPC starting.");
			return changed;
		}

		bool RacesTab(Settings::Config& c, const std::vector<std::string>& a_names)
		{
			bool changed = false;
			changed |= ImGui::Checkbox("Race voices", &c.raceVoices);
			ImGui::SameLine();
			ImGui::TextDisabled("(also on the Voice tab)");
			if (!c.raceVoices) {
				Warn("Race voices are off: everyone uses the default voices from the Voice tab.");
			}
			Desc("Pick a voice for each race and sex, or leave it on the default. Click a race's name to change how that race "
				 "shapes the voice. Your character's race is highlighted.");

			const int  mine = static_cast<int>(VoicePacks::PlayerRace());
			const int  editing = g_editRace >= 0 ? g_editRace : mine;
			const auto rowFlags = ImGui::ImGuiTableFlags_RowBg | ImGui::ImGuiTableFlags_BordersInnerH | ImGui::ImGuiTableFlags_SizingStretchProp;
			ImGui::BeginDisabled(!c.raceVoices);
			if (ImGui::BeginTable("races", 3, rowFlags)) {
				ImGui::TableSetupColumn("Race", ImGui::ImGuiTableColumnFlags_WidthStretch, 0.8f);
				ImGui::TableSetupColumn("Male voice", ImGui::ImGuiTableColumnFlags_WidthStretch, 1.6f);
				ImGui::TableSetupColumn("Female voice", ImGui::ImGuiTableColumnFlags_WidthStretch, 1.6f);
				ImGui::TableHeadersRow();
				for (int i = 0; i < Settings::kRaceCount; ++i) {
					auto& r = c.races[i];
					ImGui::PushID(i);
					ImGui::TableNextRow();
					if (i == mine) {
						ImGui::TableSetBgColor(ImGui::ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(ImGui::ImVec4{ 0.85f, 0.72f, 0.45f, 0.18f }));
					}
					ImGui::TableNextColumn();
					if (ImGui::Selectable(Settings::kRaceNames[i], i == editing)) {
						g_editRace = i;
					}
					ImGui::TableNextColumn();
					ImGui::SetNextItemWidth(-1.0f);
					changed |= PackCombo("##male", r.packMale, a_names, "(default voice)", "male");
					ImGui::TableNextColumn();
					ImGui::SetNextItemWidth(-1.0f);
					changed |= PackCombo("##female", r.packFemale, a_names, "(default voice)", "female");
					ImGui::PopID();
				}
				ImGui::EndTable();
			}

			auto& r = c.races[editing];
			ImGui::SeparatorText(std::format("How {} voices sound", Settings::kRaceNames[editing]).c_str());
			Desc("Added on top of the pack and the Voice character tab. Pitch and Speed multiply; the rest add.");
			changed |= ImGui::SliderFloat("Pitch##race", &r.pitch, 0.8f, 1.2f, "%.2f");
			changed |= ImGui::SliderFloat("Throat##race", &r.throat, -0.6f, 0.6f, "%+.2f");
			Desc("Right: bigger and deeper (Orcs). Left: smaller and lighter (Wood Elves).");
			changed |= ImGui::SliderFloat("Breath##race", &r.breath, 0.0f, 0.6f, "%.2f");
			Desc("Air in the voice: a purr for Khajiit, a hiss for Argonians, ash-rough for Dunmer.");
			changed |= ImGui::SliderFloat("Brightness##race", &r.brightness, -0.5f, 0.5f, "%+.2f");
			changed |= ImGui::SliderFloat("Expression##race", &r.expression, -0.5f, 0.5f, "%+.2f");
			changed |= ImGui::SliderFloat("Speed##race", &r.speed, 0.8f, 1.2f, "%.2f");
			Desc("How quickly the race talks: a Khajiit drawl, a quick Bosmer.");
			if (ImGui::Button("Reset this race")) {
				r = Settings::DefaultRaces()[editing];
				changed = true;
			}
			ImGui::SameLine();
			if (ImGui::Button("Reset all races")) {
				c.races = Settings::DefaultRaces();
				changed = true;
			}
			ImGui::SameLine();
			if (ImGui::Button("Hear this race")) {
				g_previewRace = editing;
				VoicePacks::SetPreviewAs(g_previewRace, g_previewSex);
				if (changed) {  // play with the values just set
					std::scoped_lock lock{ Settings::Lock() };
					Settings::Get().races = c.races;
				}
				Preview();
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Plays the Try it line as this race (and switches Speak as to it).");
			}
			ImGui::EndDisabled();
			return changed;
		}

		bool CharacterTab(Settings::Config& c, bool a_processed)
		{
			bool changed = false;
			if (!a_processed) {
				Warn("Throat, Breath, Brightness, Breaths, Room and Blur only work with Processed playback (Advanced). Expression works everywhere.");
			}
			Desc("Your own touch on top of the pack and your race. These apply to every voice.");
			ImGui::BeginDisabled(!a_processed);
			changed |= ImGui::SliderFloat("Throat", &c.throat, -1.0f, 1.0f, "%.2f");
			Desc("The size of the voice. Right: a bigger, deeper throat (broad, older, orc-like). Left: a smaller one (younger, lighter, "
				 "elf- or child-like). It moves the resonances of the voice without changing its pitch, so it changes who is "
				 "speaking rather than how high they sound.");
			changed |= ImGui::SliderFloat("Breath", &c.breath, 0.0f, 1.0f, "%.2f");
			Desc("Air in the voice. 0 is a clear, ringing tone. Around 0.3 is soft and intimate, 0.6 is husky, 1 is a whisper. "
				 "Fear and sadness add some on top.");
			changed |= ImGui::SliderFloat("Brightness", &c.brightness, -1.0f, 1.0f, "%.2f");
			Desc("Tone colour. Left: darker and more muffled, as if behind a hood or a helmet. Right: crisper and more present. "
				 "Anger and happiness brighten it, sadness darkens it.");
			changed |= ImGui::SliderFloat("Breaths", &c.breaths, 0.0f, 1.0f, "%.2f");
			Desc("A soft breath in before longer lines and in the pauses between sentences. 0 turns them off; 1 makes them easy to hear.");
			changed |= ImGui::SliderFloat("Room", &c.room, 0.0f, 1.0f, "%.2f");
			Desc("A little of the space around you, so the voice sits in the scene instead of sounding pasted on top of it. "
				 "0 is completely dry, 0.3 is a subtle small room, 1 is clearly roomy.");
			changed |= ImGui::SliderFloat("Blur", &c.blur, 0.0f, 1.0f, "%.2f");
			Desc("A soft-focus blur over the whole line: sounds lose their hard edges, as if heard through a wall or half asleep. 0 is off.");
			ImGui::EndDisabled();
			changed |= ImGui::SliderFloat("Expression", &c.expression, 0.0f, 2.0f, "%.2f");
			Desc("How animated the delivery is. 0 is a flat monotone, 1 is normal, 2 is theatrical. Emotions add or remove expression.");
			if (ImGui::Button("Reset voice character")) {
				const Settings::Config d{};
				c.throat = d.throat;
				c.breath = d.breath;
				c.brightness = d.brightness;
				c.expression = d.expression;
				c.breaths = d.breaths;
				c.room = d.room;
				c.blur = d.blur;
				changed = true;
			}
			ImGui::SameLine();
			PreviewButtons("character");
			return changed;
		}

		bool EmotionTab(Settings::Config& c)
		{
			bool        changed = false;
			const char* sources[] = { "Off", "Speech-check tags only", "Tags + mood of the NPC's reply" };
			int         source = static_cast<int>(c.emotionSource);
			if (ImGui::Combo("Emotion source", &source, sources, 3)) {
				c.emotionSource = static_cast<Settings::EmotionSource>(source);
				changed = true;
			}
			Desc("Where the mood of your line comes from. Tags: options like (Intimidate), (Persuade) or [Brawl] set anger, confidence and "
				 "so on. Reply mood: every scripted NPC reply in Skyrim has an emotion and a strength; your character matches the "
				 "mood of the exchange.");
			changed |= ImGui::SliderFloat("Emotion intensity", &c.emotionIntensity, 0.0f, 2.0f, "%.2f");
			Desc("How strongly a mood bends the voice: pitch, speed, loudness, breath, brightness, glides. 0 ignores moods, 1 is natural, 2 is exaggerated.");
			changed |= ImGui::SliderInt("Reply emotion threshold", &c.emotionThreshold, 0, 100);
			Desc("NPC reply emotions weaker than this (0-100 in the game's data) count as neutral, so mild lines don't colour your voice.");
			const char* reacts[] = { "Off", "Short lines", "Short lines + lead-in" };
			int         react = static_cast<int>(c.reactions);
			if (ImGui::Combo("Emotional reactions", &react, reacts, 3)) {
				c.reactions = static_cast<Settings::Reactions>(react);
				changed = true;
			}
			Desc("Short lines: a short emotional line becomes one reaction sound (a scoff, a sigh, a pleased hum). Lead-in: longer "
				 "emotional lines also open with one. Needs a pack with emotion folders; every bundled pack has them.");
			changed |= ImGui::Checkbox("Facial expression", &c.faceExpression);
			ImGui::BeginDisabled(!c.faceExpression);
			changed |= ImGui::SliderFloat("Expression strength", &c.faceIntensity, 0.0f, 1.0f, "%.2f");
			ImGui::EndDisabled();
			Desc("Your character's face takes on the mood while talking and for a moment after. It leaves the face alone if another mod has "
				 "set an expression.");
			return changed;
		}

		bool TimingTab(Settings::Config& c, bool a_processed)
		{
			bool changed = false;
			if (ImGui::CollapsingHeader("Vocalize", ImGui::ImGuiTreeNodeFlags_DefaultOpen)) {
				changed |= ImGui::SliderInt("Sounds per line", &c.maxVocalizations, 1, 6);
				Desc("At most this many sentences get their own sound; the rest fold into the last one. Each sound is a whole "
					 "vocalization from the pack (short, medium or long by the sentence's length), shaped by the mood and by how "
					 "the sentence ends: a question rises, \"!\" gets more energy, \"...\" trails off.");
				changed |= ImGui::SliderFloat("Pause between sounds", &c.vocalPause, 0.1f, 1.5f, "%.2f s");
				Desc("The gap between one sentence's sound and the next. A soft breath fills it if Breaths is on (Character tab).");
				changed |= ImGui::Checkbox("Lead-in from punctuation", &c.toneLeadIns);
				Desc("When the mood doesn't already open the line with an emotional sound, \"?!\" opens it with a puzzled one and an "
					 "exclaimed first sentence with a lively one. Uses the Emotion tab's reactions setting.");
			}
			if (ImGui::CollapsingHeader("Phrase")) {
				changed |= ImGui::SliderInt("Short line: up to N syllables", &c.shortMaxSyllables, 1, 20);
				changed |= ImGui::SliderInt("Medium line: up to N syllables", &c.mediumMaxSyllables, 2, 40);
				Desc("Which folder a line draws from by its length: short, medium, or long beyond that. Vocalize uses these too, per sentence.");
				changed |= ImGui::Checkbox("Add a second phrase to very long lines", &c.chainLongLines);
			}
			if (ImGui::CollapsingHeader("Babble (classic)")) {
				changed |= ImGui::SliderFloat("Syllables per blip", &c.syllablesPerBlip, 0.5f, 5.0f, "%.1f");
				Desc("How many written syllables each sound stands for. Higher means fewer, longer-spaced sounds per line.");
				changed |= ImGui::SliderFloat("Speed", &c.speed, 0.5f, 2.0f, "%.2f");
				Desc("Talking speed. Only the gaps change, not the pitch.");
				changed |= ImGui::SliderInt("Max blips per line", &c.maxBlips, 2, 60);
				changed |= ImGui::SliderFloat("Comma pause (s)", &c.commaPause, 0.0f, 0.6f, "%.2f");
				Desc("Silence at commas. Full stops inside a line get a bit more.");
				changed |= ImGui::SliderFloat("Overlap", &c.overlap, 0.0f, 0.5f, "%.2f");
				Desc("How much each syllable runs into the next. 0 is choppy and distinct, 0.3 or more is slurred and flowing.");
				ImGui::BeginDisabled(!a_processed);
				changed |= ImGui::SliderFloat("Blend", &c.blend, 0.0f, 1.0f, "%.2f");
				changed |= ImGui::SliderFloat("Hum", &c.hum, 0.0f, 1.0f, "%.2f");
				ImGui::EndDisabled();
				Desc(a_processed ? "Blend lets each syllable ring softly into the next. Hum joins a phrase's syllables with a soft "
				                   "continuous hum along one smooth pitch line. 0 plays the syllables as recorded." :
				                   "Blend and Hum need Processed playback (Advanced).");
			}
			return changed;
		}

		bool LipSyncTab(Settings::Config& c)
		{
			bool changed = false;
			changed |= ImGui::Checkbox("Animate mouth", &c.lipSync);
			ImGui::BeginDisabled(!c.lipSync);
			changed |= ImGui::SliderFloat("Mouth gain", &c.lipGain, 0.0f, 2.5f, "%.2f");
			Desc("How much loudness opens the mouth. Raise it for quiet packs.");
			changed |= ImGui::SliderFloat("Jaw open", &c.jawOpen, 0.0f, 1.0f, "%.2f");
			Desc("The widest the jaw opens on the loudest sounds.");
			changed |= ImGui::Checkbox("Vowel shapes", &c.vowelShapes);
			Desc("Each sound picks a different mouth shape, so it reads as speech rather than a flapping jaw.");
			changed |= ImGui::Checkbox("Expressive brows", &c.expressiveBrows);
			Desc("Brows lift on questions, puzzlement, surprise and exclamations.");
			changed |= ImGui::SliderFloat("Smoothing (s)", &c.mouthSmoothing, 0.005f, 0.15f, "%.3f");
			Desc("Low values are snappy, high values are soft and lazy.");
			ImGui::EndDisabled();
			return changed;
		}

		bool AdvancedTab(Settings::Config& c)
		{
			bool        changed = false;
			const char* playbacks[] = { "Processed (full voice shaping)", "Game sound engine", "AudioUtil" };
			int         pb = static_cast<int>(c.playback);
			if (ImGui::Combo("Playback", &pb, playbacks, 3)) {
				c.playback = static_cast<Settings::Playback>(pb);
				changed = true;
			}
			Desc("Processed: the plugin shapes every clip itself (throat, breath, brightness, race shaping, pitch glides) and plays it "
				 "through its own audio output, centred on you. Game sound engine: 3D-positioned on your character, pitch only. "
				 "AudioUtil: AudioUtil plays and lip-syncs the clips, pitch is ignored.");
			ImGui::TextDisabled("In use: %s.  XAudio2: %s.  AudioUtil: %s", Speech::ActivePlaybackName(),
				XAudioOut::Available() ? "ready" : "unavailable", AudioUtilBridge::VersionString().c_str());
			changed |= ImGui::Checkbox("Debug log", &c.debugLog);
			Desc("Writes every line, its syllables, mood, reply emotion and chosen clips to SilentProtagonistVoice.log.");
			if (ImGui::Button("Rescan voice packs")) {
				VoicePacks::Scan();
				g_status = std::format("Found {} voice pack(s)", VoicePacks::Names().size());
			}
			ImGui::SameLine();
			if (ImGui::Button("Save now")) {
				Settings::Save();
				g_dirty = false;
				g_status = "Saved";
			}
			Desc("Settings also save automatically when the menu closes.");
			return changed;
		}

		void __stdcall Render()
		{
			auto       c = Settings::Snapshot();
			const auto names = VoicePacks::Names();
			const bool processed = c.playback == Settings::Playback::kProcessed;
			bool       changed = false;

			WhoIsSpeaking(c);
			if (names.empty()) {
				Warn("No voice packs found in Data\\Sound\\FX\\SilentProtagonistVoice\\voices");
			}
			TryIt(c);
			ImGui::Spacing();

			if (ImGui::BeginTabBar("spvtabs")) {
				if (ImGui::BeginTabItem("Voice")) {
					changed |= VoiceTab(c, names);
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Races")) {
					changed |= RacesTab(c, names);
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Character")) {
					changed |= CharacterTab(c, processed);
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Emotion")) {
					changed |= EmotionTab(c);
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Timing")) {
					changed |= TimingTab(c, processed);
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Lip sync")) {
					changed |= LipSyncTab(c);
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Advanced")) {
					changed |= AdvancedTab(c);
					ImGui::EndTabItem();
				}
				ImGui::EndTabBar();
			}

			if (changed) {
				if (c.mediumMaxSyllables <= c.shortMaxSyllables) {
					c.mediumMaxSyllables = c.shortMaxSyllables + 1;
				}
				std::scoped_lock lock{ Settings::Lock() };
				Settings::Get() = c;
				g_dirty = true;
			}
		}

		void __stdcall OnEvent(SKSEMenuFramework::Model::EventType a_event)
		{
			if (a_event != SKSEMenuFramework::Model::EventType::kCloseMenu) {
				return;
			}
			// "Speak as" is for trying voices in the menu; the game always hears your character
			g_previewRace = -1;
			g_previewSex = -1;
			VoicePacks::SetPreviewAs(-1, -1);
			if (g_dirty) {
				Settings::Save();
				g_dirty = false;
			}
		}
	}

	void Register()
	{
		if (!SKSEMenuFramework::IsInstalled()) {
			logger::info("SKSE Menu Framework not found; edit SilentProtagonistVoice.ini instead");
			return;
		}
		SKSEMenuFramework::SetSection(MOD_NAME);
		SKSEMenuFramework::AddSectionItem("Settings", Render);
		SKSEMenuFramework::AddEvent(OnEvent, 0.0f);
		logger::info("Registered SKSE Menu Framework page");
	}
}
