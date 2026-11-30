#include "PCH.h"

#include "VoicePacks.h"

#include "Settings.h"

#include <SimpleIni.h>

namespace VoicePacks
{
	namespace
	{
		std::mutex                                                   g_lock;
		std::vector<std::shared_ptr<const Pack>>                     g_packs;
		std::unordered_map<std::string, std::vector<std::size_t>>    g_bags;  // shuffle bags, key = pack|cat
		std::unordered_map<std::string, std::size_t>                 g_last;

		std::string Lower(std::string a_s)
		{
			std::ranges::transform(a_s, a_s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_s;
		}

		std::string PathToUtf8(const std::filesystem::path& a_p)
		{
			const auto u8 = a_p.u8string();
			return std::string(u8.begin(), u8.end());
		}

		void ReadPackIni(Pack& a_pack, const std::filesystem::path& a_dir)
		{
			const auto iniPath = a_dir / "voice.ini";
			std::error_code ec;
			if (!std::filesystem::exists(iniPath, ec)) {
				return;
			}
			CSimpleIniA ini;
			ini.SetUnicode();
			if (ini.LoadFile(iniPath.string().c_str()) < 0) {
				logger::warn("Could not read {}", iniPath.string());
				return;
			}
			a_pack.description = ini.GetValue("Pack", "Description", "");
			a_pack.sex = Lower(ini.GetValue("Pack", "Sex", "any"));
			const std::string mode = Lower(ini.GetValue("Pack", "Mode", ""));
			if (mode == "auto") {
				a_pack.modeOverride = 0;
			} else if (mode == "babble") {
				a_pack.modeOverride = 1;
			} else if (mode == "phrase") {
				a_pack.modeOverride = 2;
			} else if (mode == "vocalize") {
				a_pack.modeOverride = 3;
			}
			a_pack.basePitch = std::clamp(static_cast<float>(ini.GetDoubleValue("Pack", "BasePitch", 1.0)), 0.5f, 2.0f);
			a_pack.pitchVariation = static_cast<float>(ini.GetDoubleValue("Pack", "PitchVariation", -1.0));
			a_pack.speed = std::clamp(static_cast<float>(ini.GetDoubleValue("Pack", "Speed", 1.0)), 0.4f, 2.5f);
			a_pack.gain = std::clamp(static_cast<float>(ini.GetDoubleValue("Pack", "Gain", 1.0)), 0.0f, 2.0f);
			a_pack.syllablesPerBlip = static_cast<float>(ini.GetDoubleValue("Pack", "SyllablesPerBlip", -1.0));
			a_pack.throat = std::clamp(static_cast<float>(ini.GetDoubleValue("Pack", "Throat", 0.0)), -1.0f, 1.0f);
			a_pack.breath = std::clamp(static_cast<float>(ini.GetDoubleValue("Pack", "Breath", 0.0)), -1.0f, 1.0f);
			a_pack.brightness = std::clamp(static_cast<float>(ini.GetDoubleValue("Pack", "Brightness", 0.0)), -1.0f, 1.0f);
			a_pack.expression = std::clamp(static_cast<float>(ini.GetDoubleValue("Pack", "Expression", 0.0)), -1.0f, 1.0f);
		}
	}

	Category ForEmotion(int a_emotionType)
	{
		// Emotion::Type: 0 neutral, 1 anger ... 7 puzzled
		if (a_emotionType < 1 || a_emotionType > 7) {
			return Category::kTotal;
		}
		return static_cast<Category>(static_cast<int>(Category::kAnger) + a_emotionType - 1);
	}

	std::filesystem::path RootOnDisk()
	{
		return std::filesystem::path("Data") / "Sound" / "FX" / "SilentProtagonistVoice" / "voices";
	}

	void Scan()
	{
		std::vector<std::shared_ptr<const Pack>> found;
		const auto                               root = RootOnDisk();
		std::error_code                          ec;

		if (!std::filesystem::is_directory(root, ec)) {
			logger::warn("Voice folder {} not found; no voice packs loaded", root.string());
		} else {
			for (const auto& packDir : std::filesystem::directory_iterator(root, ec)) {
				if (!packDir.is_directory()) {
					continue;
				}
				auto pack = std::make_shared<Pack>();
				pack->name = PathToUtf8(packDir.path().filename());
				ReadPackIni(*pack, packDir.path());

				for (int c = 0; c < static_cast<int>(Category::kTotal); ++c) {
					const auto catDir = packDir.path() / kFolderNames[c];
					if (!std::filesystem::is_directory(catDir, ec)) {
						continue;
					}
					std::vector<std::filesystem::path> files;
					for (const auto& f : std::filesystem::directory_iterator(catDir, ec)) {
						if (f.is_regular_file() && Lower(f.path().extension().string()) == ".wav") {
							files.push_back(f.path());
						}
					}
					std::ranges::sort(files);
					for (const auto& f : files) {
						const auto gamePath = std::format("{}\\{}\\{}\\{}", kGameRoot, pack->name, kFolderNames[c], PathToUtf8(f.filename()));
						if (auto info = Wav::Load(f, gamePath); info && info->duration > 0.02f) {
							pack->clips[c].push_back(std::move(info));
						}
					}
				}

				if (pack->Usable()) {
					logger::info("Voice pack '{}': {} syllables, {} short, {} medium, {} long, {} question, {} exclaim, {} emotion",
						pack->name, pack->Count(Category::kSyllables), pack->Count(Category::kShort), pack->Count(Category::kMedium),
						pack->Count(Category::kLong), pack->Count(Category::kQuestion), pack->Count(Category::kExclaim), pack->EmotionClipCount());
					found.push_back(std::move(pack));
				} else {
					logger::warn("Folder '{}' has no usable .wav files, skipped", pack->name);
				}
			}
		}

		std::ranges::sort(found, [](const auto& a, const auto& b) { return Lower(a->name) < Lower(b->name); });

		std::scoped_lock lock{ g_lock };
		g_packs = std::move(found);
		g_bags.clear();
		g_last.clear();
	}

	std::vector<std::string> Names()
	{
		std::scoped_lock         lock{ g_lock };
		std::vector<std::string> out;
		for (const auto& p : g_packs) {
			out.push_back(p->name);
		}
		return out;
	}

	std::shared_ptr<const Pack> Find(const std::string& a_name)
	{
		std::scoped_lock lock{ g_lock };
		const auto       want = Lower(a_name);
		for (const auto& p : g_packs) {
			if (Lower(p->name) == want) {
				return p;
			}
		}
		return nullptr;
	}

	namespace
	{
		using Settings::Race;

		std::atomic<int> g_previewRace{ -1 };
		std::atomic<int> g_previewSex{ -1 };

		// The race from its name or editor ID ("Dark Elf", "DarkElfRaceVampire", ...),
		// then from the vanilla form IDs for a renamed or translated race.
		Race RaceOf(const RE::TESRace* a_race)
		{
			if (!a_race) {
				return Race::kOther;
			}
			struct Key
			{
				const char* text;
				Race        race;
			};
			constexpr std::array kKeys{
				Key{ "argonian", Race::kArgonian }, Key{ "breton", Race::kBreton }, Key{ "dark elf", Race::kDarkElf },
				Key{ "darkelf", Race::kDarkElf }, Key{ "dunmer", Race::kDarkElf }, Key{ "high elf", Race::kHighElf },
				Key{ "highelf", Race::kHighElf }, Key{ "altmer", Race::kHighElf }, Key{ "wood elf", Race::kWoodElf },
				Key{ "woodelf", Race::kWoodElf }, Key{ "bosmer", Race::kWoodElf }, Key{ "imperial", Race::kImperial },
				Key{ "khajiit", Race::kKhajiit }, Key{ "nord", Race::kNord }, Key{ "orsimer", Race::kOrc },
				Key{ "orc", Race::kOrc }, Key{ "redguard", Race::kRedguard },
			};
			const char*       name = a_race->GetName();
			const char*       edid = a_race->GetFormEditorID();
			const std::string texts[] = { Lower(name ? name : ""), Lower(edid ? edid : "") };
			for (const auto& t : texts) {
				for (const auto& k : kKeys) {
					if (!t.empty() && t.find(k.text) != std::string::npos) {
						return k.race;
					}
				}
			}
			switch (a_race->GetFormID()) {
			case 0x13740: return Race::kArgonian;
			case 0x13741: return Race::kBreton;
			case 0x13742: return Race::kDarkElf;
			case 0x13743: return Race::kHighElf;
			case 0x13744: return Race::kImperial;
			case 0x13745: return Race::kKhajiit;
			case 0x13746: return Race::kNord;
			case 0x13747: return Race::kOrc;
			case 0x13748: return Race::kRedguard;
			case 0x13749: return Race::kWoodElf;
			default: return Race::kOther;
			}
		}

		std::shared_ptr<const Pack> AnyForSex(bool a_female)
		{
			std::scoped_lock lock{ g_lock };
			const auto       sex = a_female ? "female"s : "male"s;
			for (const auto& p : g_packs) {
				if (p->sex == sex) {
					return p;
				}
			}
			return g_packs.empty() ? nullptr : g_packs.front();
		}

		struct Resolved
		{
			Race                        race = Race::kOther;
			bool                        female = false;
			bool                        fromRace = false;
			std::shared_ptr<const Pack> pack;
		};

		Resolved Resolve(const Settings::Config& a_cfg)
		{
			Resolved r;
			r.race = g_previewRace >= 0 ? static_cast<Race>(g_previewRace.load()) : PlayerRace();
			r.female = g_previewSex >= 0 ? g_previewSex == 1 : PlayerFemale();
			if (a_cfg.raceVoices) {
				const auto& rv = a_cfg.races[static_cast<int>(r.race)];
				if (const auto& name = r.female ? rv.packFemale : rv.packMale; !name.empty()) {
					r.pack = Find(name);
					r.fromRace = r.pack != nullptr;
				}
			}
			if (!r.pack) {
				r.pack = Find(r.female ? a_cfg.packFemale : a_cfg.packMale);
			}
			if (!r.pack) {
				r.pack = AnyForSex(r.female);
			}
			return r;
		}

		// The race's shaping folded into a copy of the pack (clips are shared), so the
		// planner and renderer see it as the pack's own voice.ini offsets. Cached, as
		// this runs for every line and every slider move.
		std::shared_ptr<const Pack> Shaped(const std::shared_ptr<const Pack>& a_pack, const Settings::RaceVoice& a_rv)
		{
			const Settings::RaceVoice neutral{};
			if (a_rv.pitch == neutral.pitch && a_rv.throat == neutral.throat && a_rv.breath == neutral.breath &&
				a_rv.brightness == neutral.brightness && a_rv.expression == neutral.expression && a_rv.speed == neutral.speed) {
				return a_pack;
			}
			static std::mutex                  lock;
			static std::shared_ptr<const Pack> base, shaped;
			static Settings::RaceVoice         key;
			std::scoped_lock                   guard{ lock };
			if (base == a_pack && key == a_rv && shaped) {
				return shaped;
			}
			auto copy = std::make_shared<Pack>(*a_pack);
			copy->basePitch *= a_rv.pitch;
			copy->speed *= a_rv.speed;
			copy->throat = std::clamp(copy->throat + a_rv.throat, -1.0f, 1.0f);
			copy->breath = std::clamp(copy->breath + a_rv.breath, 0.0f, 1.0f);
			copy->brightness = std::clamp(copy->brightness + a_rv.brightness, -1.0f, 1.0f);
			copy->expression += a_rv.expression;
			base = a_pack;
			key = a_rv;
			shaped = std::move(copy);
			return shaped;
		}
	}

	Settings::Race PlayerRace()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		return RaceOf(player ? player->GetRace() : nullptr);
	}

	bool PlayerFemale()
	{
		if (auto* player = RE::PlayerCharacter::GetSingleton()) {
			if (auto* base = player->GetActorBase()) {
				return base->GetSex() == RE::SEXES::kFemale;
			}
		}
		return false;
	}

	void SetPreviewAs(int a_race, int a_sex)
	{
		g_previewRace = a_race >= 0 && a_race < Settings::kRaceCount ? a_race : -1;
		g_previewSex = a_sex == 0 || a_sex == 1 ? a_sex : -1;
	}

	Choice CurrentChoice()
	{
		const auto r = Resolve(Settings::Snapshot());
		return { r.race, r.female, r.fromRace, r.pack ? r.pack->name : ""s };
	}

	std::shared_ptr<const Pack> ForPlayer()
	{
		const auto cfg = Settings::Snapshot();
		const auto r = Resolve(cfg);
		if (!r.pack || !cfg.raceVoices) {
			return r.pack;
		}
		return Shaped(r.pack, cfg.races[static_cast<int>(r.race)]);
	}

	std::shared_ptr<Wav::Info> Pick(const Pack& a_pack, Category a_cat, std::mt19937& a_rng)
	{
		const auto& list = a_pack.clips[static_cast<int>(a_cat)];
		if (list.empty()) {
			return nullptr;
		}
		if (list.size() == 1) {
			return list.front();
		}

		std::scoped_lock lock{ g_lock };
		const auto       key = std::format("{}|{}", a_pack.name, static_cast<int>(a_cat));
		auto&            bag = g_bags[key];
		if (bag.empty()) {
			bag.resize(list.size());
			for (std::size_t i = 0; i < bag.size(); ++i) {
				bag[i] = i;
			}
			std::ranges::shuffle(bag, a_rng);
			// never start a new round with the clip that ended the last one
			if (auto it = g_last.find(key); it != g_last.end() && bag.back() == it->second) {
				std::swap(bag.back(), bag.front());
			}
		}
		const auto idx = bag.back();
		bag.pop_back();
		g_last[key] = idx;
		return idx < list.size() ? list[idx] : list.front();
	}
}
