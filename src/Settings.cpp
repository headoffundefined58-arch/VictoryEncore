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
		if (first == std::string::npos) {
			return {};
		}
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
			if (!line.empty() && line.back() == '\r') {
				line.pop_back();
			}
			const auto trimmed = Trim(line);
			if (trimmed.empty() || trimmed[0] == ';' || trimmed[0] == '#' || trimmed[0] == '[') {
				continue;
			}
			const auto eq = trimmed.find('=');
			if (eq == std::string::npos) {
				continue;
			}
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
		if (it == a_map.end() || it->second.empty()) {
			return a_default;
		}
		try {
			return std::stof(it->second);
		} catch (...) {
			return a_default;
		}
	}

	int GetInt(const IniMap& a_map, const char* a_key, int a_default)
	{
		const auto it = a_map.find(a_key);
		if (it == a_map.end() || it->second.empty()) {
			return a_default;
		}
		try {
			const std::string& s = it->second;
			return static_cast<int>(std::stoul(s, nullptr,
				(s.size() > 2 && (s[0] == '0') && (s[1] == 'x' || s[1] == 'X')) ? 16 : 10));
		} catch (...) {
			return a_default;
		}
	}

	bool GetBool(const IniMap& a_map, const char* a_key, bool a_default)
	{
		const auto it = a_map.find(a_key);
		if (it == a_map.end() || it->second.empty()) {
			return a_default;
		}
		const auto v = Lower(it->second);
		return v == "1" || v == "true" || v == "yes" || v == "on";
	}

	std::string GetStr(const IniMap& a_map, const char* a_key, const std::string& a_default)
	{
		const auto it = a_map.find(a_key);
		return it == a_map.end() ? a_default : it->second;
	}

	std::string IniPath()
	{
		{
			std::ifstream f(kIniFile);
			if (f.is_open()) {
				return kIniFile;
			}
		}
		{
			std::ifstream f(kIniAlt);
			if (f.is_open()) {
				return kIniAlt;
			}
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
		if (f.is_open()) {
			Parse(f, map);
		} else {
			spdlog::warn("[VictoryEncore] ini not found, using defaults: {}", kIniFile);
		}

		Settings s{};
		s.enabled = GetBool(map, "benabled", true);
		s.encoreKey = GetInt(map, "encorekey", 0x79);
		s.encoreWindow = GetFloat(map, "encorewindow", 3.0f);
		s.victoryDelay = GetFloat(map, "victorydelay", 1.2f);
		s.enemySearchRadius = GetFloat(map, "enemysearchradius", 12000.0f);
		s.minKills = GetInt(map, "minkills", 1);
		s.includeFollowers = GetBool(map, "bincludefollowers", true);
		s.killerVictoryShowcase = GetBool(map, "bkillervictoryshowcase", true);
		s.menuLanguage = std::clamp(GetInt(map, "menulanguage", 0), 0, 2);
		s.introDuration = GetFloat(map, "introduration", 20.0f);
		s.autoDetectIntro = GetBool(map, "bautodetectintro", true);
		s.introMin = GetFloat(map, "intromin", 3.0f);
		s.introMax = GetFloat(map, "intromax", 60.0f);
		s.autoBPM = GetBool(map, "bautobpm", true);
		s.killSegmentDuration = GetFloat(map, "killsegmentduration", 2.2f);
		s.segmentTransitions = GetBool(map, "bsegmenttransitions", true);
		s.bpm = GetFloat(map, "bpm", 120.0f);
		s.beatShakeStrength = GetFloat(map, "beatshakestrength", 0.35f);
		s.dollyZoomStrength = GetFloat(map, "dollyzoomstrength", 1.0f);
		s.cameraOrbitSpeed = GetFloat(map, "cameraorbitspeed", 18.0f);
		s.stageLightR = GetFloat(map, "stagelightr", 0.72f);
		s.stageLightG = GetFloat(map, "stagelightg", 0.20f);
		s.stageLightB = GetFloat(map, "stagelightb", 0.95f);
		s.stageLightIntensity = GetFloat(map, "stagelightintensity", 2.5f);
		s.useCorpseTarget = GetBool(map, "busecorpsetarget", false);
		s.musicSound = GetStr(map, "musicsound", "VE_ShowcaseMusic");
		s.musicFile = GetStr(map, "musicfile", "Data\\Sound\\SFX\\VictoryEncore\\showcase.wav");
		s.musicTrack = GetStr(map, "musictrack", "");
		s.musicDuration = GetFloat(map, "musicduration", 32.0f);
		s.musicVolume = GetFloat(map, "musicvolume", 0.85f);
		s.useCatalogDance = GetBool(map, "usecatalogdance", true);
		s.danceToken = GetInt(map, "dancetoken", 0);
		s.danceEvent = GetStr(map, "danceevent", "");

		s.killSegmentDuration = std::max(0.4f, s.killSegmentDuration);
		s.bpm = std::max(30.0f, s.bpm);
		s.musicVolume = std::clamp(s.musicVolume, 0.0f, 1.0f);
		s.introDuration = std::max(1.0f, s.introDuration);
		s.musicDuration = std::max(s.introDuration + 1.0f, s.musicDuration);
		s.introMin = std::clamp(s.introMin, 0.0f, 30.0f);
		s.introMax = std::max(s.introMin + 1.0f, s.introMax);
		s.enemySearchRadius = std::max(500.0f, s.enemySearchRadius);
		s.victoryDelay = std::max(0.1f, s.victoryDelay);
		s.menuLanguage = std::clamp(s.menuLanguage, 0, 2);

		g_settings = s;
		spdlog::info("[VictoryEncore] settings loaded: encoreKey=0x{:X} autoIntro={} "
		             "fallbackIntro={:.1f}s music={} track='{}' file='{}' followers={} "
		             "killerShowcase={} lang={} catalogDance={} danceToken={}",
			s.encoreKey, s.autoDetectIntro, s.introDuration, s.musicSound,
			s.musicTrack, s.musicFile, s.includeFollowers, s.killerVictoryShowcase,
			s.menuLanguage, s.useCatalogDance, s.danceToken);
	}

	void Settings::Save()
	{
		const auto path = IniPath();
		std::ifstream in(path);
		std::vector<std::string> lines;
		std::string line;
		while (std::getline(in, line)) {
			if (!line.empty() && line.back() == '\r') {
				line.pop_back();
			}
			lines.push_back(line);
		}

		const auto& s = g_settings;
		const std::vector<std::pair<const char*, std::string>> values = {
			{ "benabled", s.enabled ? "1" : "0" },
			{ "encorekey", fmt::format("0x{:X}", s.encoreKey) },
			{ "encorewindow", fmt::format("{:.2f}", s.encoreWindow) },
			{ "victorydelay", fmt::format("{:.2f}", s.victoryDelay) },
			{ "enemysearchradius", fmt::format("{:.1f}", s.enemySearchRadius) },
			{ "minkills", std::to_string(s.minKills) },
			{ "bincludefollowers", s.includeFollowers ? "1" : "0" },
			{ "bkillervictoryshowcase", s.killerVictoryShowcase ? "1" : "0" },
			{ "menulanguage", std::to_string(s.menuLanguage) },
			{ "introduration", fmt::format("{:.2f}", s.introDuration) },
			{ "bautodetectintro", s.autoDetectIntro ? "1" : "0" },
			{ "intromin", fmt::format("{:.2f}", s.introMin) },
			{ "intromax", fmt::format("{:.2f}", s.introMax) },
			{ "bautobpm", s.autoBPM ? "1" : "0" },
			{ "killsegmentduration", fmt::format("{:.2f}", s.killSegmentDuration) },
			{ "bsegmenttransitions", s.segmentTransitions ? "1" : "0" },
			{ "bpm", fmt::format("{:.1f}", s.bpm) },
			{ "beatshakestrength", fmt::format("{:.2f}", s.beatShakeStrength) },
			{ "dollyzoomstrength", fmt::format("{:.2f}", s.dollyZoomStrength) },
			{ "cameraorbitspeed", fmt::format("{:.2f}", s.cameraOrbitSpeed) },
			{ "stagelightr", fmt::format("{:.3f}", s.stageLightR) },
			{ "stagelightg", fmt::format("{:.3f}", s.stageLightG) },
			{ "stagelightb", fmt::format("{:.3f}", s.stageLightB) },
			{ "stagelightintensity", fmt::format("{:.2f}", s.stageLightIntensity) },
			{ "busecorpsetarget", s.useCorpseTarget ? "1" : "0" },
			{ "musicsound", s.musicSound },
			{ "musicfile", s.musicFile },
			{ "musictrack", s.musicTrack },
			{ "musicduration", fmt::format("{:.2f}", s.musicDuration) },
			{ "musicvolume", fmt::format("{:.2f}", s.musicVolume) },
			{ "usecatalogdance", s.useCatalogDance ? "1" : "0" },
			{ "dancetoken", std::to_string(s.danceToken) },
			{ "danceevent", s.danceEvent },
		};

		std::vector<bool> written(values.size(), false);
		for (auto& line : lines) {
			const auto trimmed = Trim(line);
			if (trimmed.empty() || trimmed[0] == ';' || trimmed[0] == '#' || trimmed[0] == '[') {
				continue;
			}
			const auto eq = trimmed.find('=');
			if (eq == std::string::npos) {
				continue;
			}
			const auto key = Lower(Trim(trimmed.substr(0, eq)));
			for (std::size_t i = 0; i < values.size(); ++i) {
				if (key == values[i].first) {
					const auto indent = line.find_first_not_of(" \t");
					line = (indent == std::string::npos ? std::string{} : line.substr(0, indent)) +
					       values[i].first + " = " + values[i].second;
					written[i] = true;
					break;
				}
			}
		}

		// Append keys added by newer versions under the matching section.
		std::string section;
		for (std::size_t i = 0; i < values.size(); ++i) {
			if (written[i]) {
				continue;
			}
			std::string want;
			const std::string k = values[i].first;
			if (k == "encorekey" || k == "encorewindow" || k == "benabled") {
				want = "General";
			} else if (k == "victorydelay" || k == "enemysearchradius" || k == "minkills" ||
			           k == "bincludefollowers" || k == "bkillervictoryshowcase") {
				want = "Combat";
			} else if (k == "introduration" || k == "killsegmentduration" || k == "bsegmenttransitions" ||
			           k == "bpm" || k == "beatshakestrength" || k == "dollyzoomstrength" ||
			           k == "cameraorbitspeed" || k == "stagelightr" || k == "stagelightg" ||
			           k == "stagelightb" || k == "stagelightintensity" || k == "busecorpsetarget") {
				want = "Showcase";
			} else if (k == "musicsound" || k == "musicfile" || k == "musictrack" ||
			           k == "bautodetectintro" || k == "intromin" || k == "intromax" ||
			           k == "bautobpm" || k == "musicduration" || k == "musicvolume") {
				want = "Music";
			} else {
				want = "Dance";
			}
			if (want != section) {
				lines.push_back("");
				lines.push_back("[" + want + "]");
				section = want;
			}
			lines.push_back(std::string(values[i].first) + " = " + values[i].second);
		}

		std::ofstream out(path, std::ios::trunc);
		if (!out.is_open()) {
			spdlog::warn("[VictoryEncore] cannot save ini: {}", path);
			return;
		}
		for (const auto& line : lines) {
			out << line << '\n';
		}
		spdlog::info("[VictoryEncore] settings saved to {}", path);
	}

	const Settings& Settings::Get()
	{
		return g_settings;
	}

	Settings& Settings::Mutable()
	{
		return g_settings;
	}
}
