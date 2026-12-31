#include "PCH.h"

#include "Settings.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
	using namespace VE;

	constexpr const char* kIniFile = "Data\\SKSE\\Plugins\\VictoryEncore.ini";
	constexpr const char* kIniAlt = "..\\Data\\SKSE\\Plugins\\VictoryEncore.ini";

	Settings g_settings{};

	std::string Trim(std::string a_value)
	{
		const auto first = a_value.find_first_not_of(" \t\r\n");
		if (first == std::string::npos) return {};
		const auto last = a_value.find_last_not_of(" \t\r\n");
		return a_value.substr(first, last - first + 1);
	}

	std::string Lower(std::string a_value)
	{
		std::transform(a_value.begin(), a_value.end(), a_value.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return a_value;
	}

	using IniMap = std::unordered_map<std::string, std::string>;

	void Parse(std::ifstream& a_stream, IniMap& a_out)
	{
		std::string line;
		while (std::getline(a_stream, line)) {
			if (!line.empty() && line.back() == '\r') line.pop_back();
			const auto trimmed = Trim(line);
			if (trimmed.empty() || trimmed[0] == ';' || trimmed[0] == '#' || trimmed[0] == '[') {
				continue;
			}
			const auto eq = trimmed.find('=');
			if (eq == std::string::npos) continue;
			auto value = Trim(trimmed.substr(eq + 1));
			if (const auto semi = value.find(';'); semi != std::string::npos) {
				value = Trim(value.substr(0, semi));
			}
			a_out[Lower(Trim(trimmed.substr(0, eq)))] = value;
		}
	}

	float GetFloat(const IniMap& a_map, const char* a_key, float a_default)
	{
		const auto it = a_map.find(a_key);
		if (it == a_map.end() || it->second.empty()) return a_default;
		try { return std::stof(it->second); } catch (...) { return a_default; }
	}

	int GetInt(const IniMap& a_map, const char* a_key, int a_default)
	{
		const auto it = a_map.find(a_key);
		if (it == a_map.end() || it->second.empty()) return a_default;
		try {
			const std::string& s = it->second;
			return static_cast<int>(std::stoul(s, nullptr,
				(s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 16 : 10));
		} catch (...) { return a_default; }
	}

	bool GetBool(const IniMap& a_map, const char* a_key, bool a_default)
	{
		const auto it = a_map.find(a_key);
		if (it == a_map.end() || it->second.empty()) return a_default;
		const auto v = Lower(it->second);
		return v == "1" || v == "true" || v == "yes" || v == "on";
	}

	std::string GetStr(const IniMap& a_map, const char* a_key, const std::string& a_default)
	{
		const auto it = a_map.find(a_key);
		return it == a_map.end() ? a_default : it->second;
	}

	std::vector<std::string> SplitList(const std::string& a_value, char a_sep = ',')
	{
		std::vector<std::string> out;
		std::size_t start = 0;
		while (start <= a_value.size()) {
			const auto comma = a_value.find(a_sep, start);
			const auto part = Trim(comma == std::string::npos
				? a_value.substr(start) : a_value.substr(start, comma - start));
			if (!part.empty()) out.push_back(part);
			if (comma == std::string::npos) break;
			start = comma + 1;
		}
		return out;
	}

	void ParseFormation(const std::string& a_value, std::array<DancerOffset, Settings::kMaxDancerSlots>& a_out)
	{
		a_out = {};
		const auto entries = SplitList(a_value, ';');
		for (std::size_t i = 0; i < entries.size() && i < a_out.size(); ++i) {
			const auto vals = SplitList(entries[i], ',');
			if (vals.size() < 3) continue;
			try {
				a_out[i] = DancerOffset{ std::stof(vals[0]), std::stof(vals[1]), std::stof(vals[2]) };
			} catch (...) {
			}
		}
	}

	std::string FormatFormation(const std::array<DancerOffset, Settings::kMaxDancerSlots>& a_in)
	{
		std::string out;
		for (std::size_t i = 0; i < a_in.size(); ++i) {
			if (i) out += ';';
			out += fmt::format("{:.1f},{:.1f},{:.1f}", a_in[i].x, a_in[i].y, a_in[i].angle);
		}
		return out;
	}

	std::string IniPath()
	{
		for (const char* p : { kIniFile, kIniAlt }) {
			std::ifstream f(p);
			if (f.is_open()) return p;
		}
		return kIniFile;
	}
}

namespace VE
{
	void Settings::Load()
	{
		IniMap map;
		std::ifstream f(IniPath());
		if (f.is_open()) Parse(f, map);
		else spdlog::warn("[VictoryEncore] ini not found, using defaults: {}", kIniFile);

		Settings s{};
		const std::string langRaw = GetStr(map, "menulanguage", "");
		if (langRaw == "0") s.menuLanguage.clear();
		else if (langRaw == "1") s.menuLanguage = "CHINESE";
		else if (langRaw == "2") s.menuLanguage = "English";
		else s.menuLanguage = langRaw;

		s.playerVictory = GetBool(map, "bplayervictory", GetBool(map, "benabled", true));
		s.followerVictory = GetBool(map, "bfollowervictory", true);
		s.npcVictory = GetBool(map, "bnpcvictory", GetBool(map, "bkillervictoryshowcase", true));
		s.addPartners = GetBool(map, "baddpartners", GetBool(map, "bdancewithfollowers", true));
		s.dancePartners = SplitList(GetStr(map, "dancepartners", ""));
		if (map.contains("musicvolumepercent")) {
			s.musicVolumePct = GetInt(map, "musicvolumepercent", 85);
		} else {
			const float legacy = GetFloat(map, "musicvolume", 0.85f);
			const float pct = legacy <= 1.0f ? legacy * 100.0f : legacy;
			s.musicVolumePct = static_cast<int>(std::lround(pct / 5.0f)) * 5;
		}
		s.danceToken = GetInt(map, "dancetoken", 0);

		s.maxDancers = std::clamp(GetInt(map, "maxdancers", 5), 1,
			static_cast<int>(Settings::kMaxDancerSlots));
		s.unequipWeapons = GetBool(map, "bunequipweapons", true);
		s.unequipShield = GetBool(map, "bunequipshield", true);
		s.useTCL = GetBool(map, "busetcl", false);
		s.toggleAI = GetBool(map, "btoggleai", true);
		s.toggleMenus = GetBool(map, "btogglemenus", false);
		s.toggleNotifications = GetBool(map, "btogglenotifications", false);
		s.formationSlot = std::clamp(GetInt(map, "formationslot", 0), 0,
			static_cast<int>(Settings::kFormationSlots) - 1);
		ParseFormation(GetStr(map, "formation", ""), s.formation);
		bool formationEmpty = true;
		for (const auto& o : s.formation) {
			if (o.x != 0.0f || o.y != 0.0f || o.angle != 0.0f) { formationEmpty = false; break; }
		}
		if (formationEmpty) {
			const float xs[] = { 0.0f, 150.0f, -150.0f, 0.0f, 0.0f,
			                     150.0f, -150.0f, 150.0f, -150.0f, 0.0f };
			const float ys[] = { 0.0f, 0.0f, 0.0f, 150.0f, -150.0f,
			                     150.0f, -150.0f, -150.0f, 150.0f, 0.0f };
			for (std::size_t i = 0; i < s.formation.size(); ++i) {
				s.formation[i] = DancerOffset{ xs[i], ys[i], 0.0f };
			}
		}
		for (std::size_t k = 0; k < s.savedFormations.size(); ++k) {
			const auto key = fmt::format("savedformation{}", k);
			ParseFormation(GetStr(map, key.c_str(), ""), s.savedFormations[k]);
		}

		s.victoryDelay = GetFloat(map, "victorydelay", 1.2f);
		s.randomDanceOnVictory = GetBool(map, "brandomdanceonvictory", true);
		s.useCustomMusic = GetBool(map, "busecustommusic", false);
		s.customMusicFile = GetStr(map, "custommusicfile", "");
		s.detectSongIntro = GetBool(map, "bdetectsongintro", true);
		// Separate entries: Insert starts the dance, P toggles preview.
		// New ini keys so an old "previewhotkey=45" value cannot collide
		// with the dance-start key.
		s.danceStartHotkey = GetInt(map, "dancestarthotkey", 0x2D);
		s.previewHotkey = GetInt(map, "previewtogglehotkey", 0x50);
		s.previewNextHotkey = GetInt(map, "previewnexthotkey", 0x27);
		s.previewPrevHotkey = GetInt(map, "previewprevhotkey", 0x25);
		if (s.previewHotkey == s.danceStartHotkey) {
			s.previewHotkey = s.previewHotkey == 0x50 ? 0x2D : 0x50;
		}
		s.enemySearchRadius = GetFloat(map, "enemysearchradius", 12000.0f);
		s.minKills = GetInt(map, "minkills", 1);
		s.killSegmentDuration = GetFloat(map, "killsegmentduration", 2.2f);
		s.finisherPriority = GetBool(map, "bfinisherpriority", true);
		s.useCorpseTarget = GetBool(map, "busecorpsetarget", false);
		s.introReplaySeconds = GetFloat(map, "introreplayseconds", 6.0f);
		s.manualCameraIdleTimeout = GetFloat(map, "manualcameraidletimeout", 4.0f);
		s.cameraOrbitSpeed = GetFloat(map, "cameraorbitspeed", 18.0f);
		s.idleCinematicCamera = GetBool(map, "bidlecinematiccamera", true);
		s.ldaRoot = GetStr(map, "ldaroot", s.ldaRoot);

		s.musicVolumePct = std::clamp(s.musicVolumePct, 0, 100);
		s.victoryDelay = std::max(0.1f, s.victoryDelay);
		s.enemySearchRadius = std::max(500.0f, s.enemySearchRadius);
		s.manualCameraIdleTimeout = std::clamp(s.manualCameraIdleTimeout, 0.5f, 60.0f);
		g_settings = s;
		spdlog::info("[VictoryEncore] settings loaded: player={} follower={} npc={} volume={}%",
			s.playerVictory, s.followerVictory, s.npcVictory, s.musicVolumePct);
	}

	void Settings::Save()
	{
		const auto path = IniPath();
		std::ifstream in(path);
		std::vector<std::string> lines;
		std::string line;
		while (std::getline(in, line)) {
			if (!line.empty() && line.back() == '\r') line.pop_back();
			lines.push_back(line);
		}

		const auto& s = g_settings;
		std::string partners;
		for (std::size_t i = 0; i < s.dancePartners.size(); ++i) {
			if (i) partners += ",";
			partners += s.dancePartners[i];
		}
		std::vector<std::pair<std::string, std::string>> values = {
			{ "bplayervictory", s.playerVictory ? "1" : "0" },
			{ "bfollowervictory", s.followerVictory ? "1" : "0" },
			{ "bnpcvictory", s.npcVictory ? "1" : "0" },
			{ "baddpartners", s.addPartners ? "1" : "0" },
			{ "dancepartners", partners },
			{ "menulanguage", s.menuLanguage },
			{ "musicvolumepercent", std::to_string(s.musicVolumePct) },
			{ "musicvolume", fmt::format("{:.2f}", s.VolumeRatio()) },
			{ "dancetoken", std::to_string(s.danceToken) },
			{ "brandomdanceonvictory", s.randomDanceOnVictory ? "1" : "0" },
			{ "busecustommusic", s.useCustomMusic ? "1" : "0" },
			{ "custommusicfile", s.customMusicFile },
			{ "bdetectsongintro", s.detectSongIntro ? "1" : "0" },
			{ "dancestarthotkey", std::to_string(s.danceStartHotkey) },
			{ "previewtogglehotkey", std::to_string(s.previewHotkey) },
			{ "previewnexthotkey", std::to_string(s.previewNextHotkey) },
			{ "previewprevhotkey", std::to_string(s.previewPrevHotkey) },
			{ "maxdancers", std::to_string(s.maxDancers) },
			{ "bunequipweapons", s.unequipWeapons ? "1" : "0" },
			{ "bunequipshield", s.unequipShield ? "1" : "0" },
			{ "busetcl", s.useTCL ? "1" : "0" },
			{ "btoggleai", s.toggleAI ? "1" : "0" },
			{ "btogglemenus", s.toggleMenus ? "1" : "0" },
			{ "btogglenotifications", s.toggleNotifications ? "1" : "0" },
			{ "formationslot", std::to_string(s.formationSlot) },
			{ "formation", FormatFormation(s.formation) },
			{ "victorydelay", fmt::format("{:.2f}", s.victoryDelay) },
			{ "enemysearchradius", fmt::format("{:.1f}", s.enemySearchRadius) },
			{ "minkills", std::to_string(s.minKills) },
			{ "killsegmentduration", fmt::format("{:.2f}", s.killSegmentDuration) },
			{ "bfinisherpriority", s.finisherPriority ? "1" : "0" },
			{ "busecorpsetarget", s.useCorpseTarget ? "1" : "0" },
			{ "introreplayseconds", fmt::format("{:.1f}", s.introReplaySeconds) },
			{ "manualcameraidletimeout", fmt::format("{:.1f}", s.manualCameraIdleTimeout) },
			{ "cameraorbitspeed", fmt::format("{:.1f}", s.cameraOrbitSpeed) },
			{ "bidlecinematiccamera", s.idleCinematicCamera ? "1" : "0" },
			{ "ldaroot", s.ldaRoot },
		};

		for (std::size_t k = 0; k < s.savedFormations.size(); ++k) {
			values.emplace_back(fmt::format("savedformation{}", k),
				FormatFormation(s.savedFormations[k]));
		}

		std::vector<bool> written(values.size(), false);
		for (auto& l : lines) {
			const auto trimmed = Trim(l);
			if (trimmed.empty() || trimmed[0] == ';' || trimmed[0] == '#' || trimmed[0] == '[') {
				continue;
			}
			const auto eq = trimmed.find('=');
			if (eq == std::string::npos) continue;
			const auto key = Lower(Trim(trimmed.substr(0, eq)));
			for (std::size_t i = 0; i < values.size(); ++i) {
				if (key == values[i].first) {
					const auto indent = l.find_first_not_of(" \t");
					l = (indent == std::string::npos ? std::string{} : l.substr(0, indent)) +
					    values[i].first + " = " + values[i].second;
					written[i] = true;
					break;
				}
			}
		}

		std::string section;
		for (std::size_t i = 0; i < values.size(); ++i) {
			if (written[i]) continue;
			const std::string k = values[i].first;
			std::string want;
			if (k == "bplayervictory" || k == "bfollowervictory" || k == "bnpcvictory" ||
			    k == "baddpartners" || k == "dancepartners" || k == "menulanguage" ||
			    k == "musicvolume" || k == "musicvolumepercent" || k == "dancetoken" ||
			    k == "brandomdanceonvictory" || k == "busecustommusic" ||
			    k == "custommusicfile" || k == "bdetectsongintro" ||
			    k.starts_with("maxdancers") || k.starts_with("bunequip") ||
			    k.starts_with("busetcl") || k.starts_with("btoggle") ||
			    k.starts_with("formation") || k.starts_with("savedformation")) {
				want = "General";
			} else if (k == "victorydelay" || k == "enemysearchradius" || k == "minkills") {
				want = "Combat";
			} else {
				want = "Showcase";
			}
			if (want != section) {
				lines.push_back("");
				lines.push_back("[" + want + "]");
				section = want;
			}
			lines.push_back(k + " = " + values[i].second);
		}

		std::ofstream out(path, std::ios::trunc);
		if (!out.is_open()) {
			spdlog::warn("[VictoryEncore] cannot save ini: {}", path);
			return;
		}
		for (const auto& l : lines) out << l << '\n';
		spdlog::info("[VictoryEncore] settings auto-saved to {}", path);
	}

	const Settings& Settings::Get() { return g_settings; }
	Settings& Settings::Mutable() { return g_settings; }
}
