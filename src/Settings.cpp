#include "PCH.h"

#include "Settings.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unordered_map>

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
}

namespace VE
{
	void Settings::Load()
	{
		IniMap map;
		std::ifstream f(kIniFile);
		if (!f.is_open()) {
			f.open(kIniAlt);
		}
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

		g_settings = s;
		spdlog::info("[VictoryEncore] settings loaded: encoreKey=0x{:X} autoIntro={} "
		             "fallbackIntro={:.1f}s music={} file='{}' catalogDance={} "
		             "danceToken={} bpm={:.0f} shake={:.2f} dolly={:.2f}",
			s.encoreKey, s.autoDetectIntro, s.introDuration, s.musicSound,
			s.musicFile, s.useCatalogDance, s.danceToken, s.bpm,
			s.beatShakeStrength, s.dollyZoomStrength);
	}

	const Settings& Settings::Get()
	{
		return g_settings;
	}
}
