#include "PCH.h"

#include "I18n.h"
#include "Settings.h"

#include <algorithm>
#include <cctype>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace
{
	constexpr const char* kEnglish[static_cast<int>(VE::I18n::Str::Count)] = {
		"Skyrim's Language",
		"Enable Player Victory Showcase",
		"Enable Follower Victory Showcase",
		"Enable NPC Victory Showcase",
		"Add Dance Partners",
		"No followers in your party",
		"Restore Idle Standby Camera",
		"Dance & Music",
		"Select Dance",
		"Dance List",
		"Select Music",
		"Music List",
		"Stop Preview",
		"Volume",
		"Troupe",
		"Max Number Of Dancers",
		"Dismiss",
		"Save formation",
		"Load formation",
		"Position",
		"Set Position (player front)",
		"Assign Character",
		"Dancer",
		"Dancer Position Y",
		"Dancer Position X",
		"Dancer Angle",
		"Settings",
		"Unequip Weapons and Arrows",
		"Unequip Shield",
		"Use TCL",
		"Toggle AI",
		"Toggle Menu",
		"Toggle Notification",
		"dancers",
		"Default Formation",
		"Formation",
		"Current Music",
		"None",
		"VictoryEncore",
		"Trigger Random Dance On Victory",
		"Use Custom Music",
		"Custom Music Track",
		"LDA:R - Actor management##LdaActorManager",
		"Performers",
		"Empty",
		"Current position at start",
		"Placed on stage",
		"Set position",
		"Change position",
		"Camera anchor",
		"Unassign",
		"Replace NPC",
		"Assign NPC",
		"Assign player",
		"Back to performance setup",
	};

	std::vector<std::string> g_languages{};
	std::string g_skyrimLanguage{ "ENGLISH" };
	std::map<std::string, std::unordered_map<std::string, std::string>, std::less<>> g_tables{};
	std::string g_active{};

	std::string Lower(std::string a_value)
	{
		std::transform(a_value.begin(), a_value.end(), a_value.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return a_value;
	}

	std::string Trim(std::string a_value)
	{
		const auto b = a_value.find_first_not_of(" \t\r\n");
		if (b == std::string::npos) return {};
		const auto e = a_value.find_last_not_of(" \t\r\n");
		return a_value.substr(b, e - b + 1);
	}

	std::string UnescapeJSON(const std::string& a_in)
	{
		std::string out;
		out.reserve(a_in.size());
		for (std::size_t i = 0; i < a_in.size(); ++i) {
			if (a_in[i] == '\\' && i + 1 < a_in.size()) {
				const char c = a_in[++i];
				if (c == 'n') out += '\n';
				else if (c == 't') out += '\t';
				else if (c == 'r') out += '\r';
				else out += c;
			} else {
				out += a_in[i];
			}
		}
		return out;
	}

	bool ReadJSONPair(const std::string& a_line, std::string& a_key, std::string& a_value)
	{
		const auto c1 = a_line.find(':');
		if (c1 == std::string::npos) return false;
		auto key = Trim(a_line.substr(0, c1));
		if (key.size() < 2 || key.front() != '"' || key.back() != '"') return false;
		auto val = Trim(a_line.substr(c1 + 1));
		while (!val.empty() && (val.back() == ',' || val.back() == '\r')) val.pop_back();
		if (val.size() < 2 || val.front() != '"' || val.back() != '"') return false;
		a_key = UnescapeJSON(key.substr(1, key.size() - 2));
		a_value = UnescapeJSON(val.substr(1, val.size() - 2));
		return !a_key.empty();
	}

	std::string ReadLanguageFromIni(const std::filesystem::path& a_path)
	{
		std::ifstream f(a_path);
		if (!f.is_open()) return {};
		std::string line;
		bool inGeneral = false;
		while (std::getline(f, line)) {
			auto t = Trim(line);
			if (t.empty() || t.front() == ';' || t.front() == '#') continue;
			if (t.front() == '[' && t.back() == ']') {
				inGeneral = Lower(t.substr(1, t.size() - 2)) == "general";
				continue;
			}
			if (!inGeneral) continue;
			const auto eq = t.find('=');
			if (eq == std::string::npos) continue;
			if (Lower(Trim(t.substr(0, eq))) == "slanguage") {
				const auto lang = Trim(t.substr(eq + 1));
				if (!lang.empty()) return lang;
			}
		}
		return {};
	}

	std::string DetectSkyrimLanguage()
	{
		// MO2 redirects GetPrivateProfileStringW to the active profile's ini.
		wchar_t buf[64]{};
		::GetPrivateProfileStringW(L"General", L"sLanguage", L"", buf, 64, L"skyrim.ini");
		if (buf[0]) {
			char out[128]{};
			std::wcstombs(out, buf, sizeof(out) - 1);
			return std::string(out);
		}

		const std::filesystem::path candidates[] = {
			"skyrimcustom.ini",
			"skyrim.ini",
			"..\\skyrimcustom.ini",
			"..\\skyrim.ini",
		};
		for (const auto& p : candidates) {
			const auto lang = ReadLanguageFromIni(p);
			if (!lang.empty()) return lang;
		}
		if (const char* home = std::getenv("USERPROFILE")) {
			for (const char* game : { "Skyrim Special Edition", "Skyrim Anniversary Edition" }) {
				const std::filesystem::path base =
					std::filesystem::path(home) / "Documents" / "My Games" / game;
				for (const char* name : { "SkyrimCustom.ini", "Skyrim.ini" }) {
					const auto lang = ReadLanguageFromIni(base / name);
					if (!lang.empty()) return lang;
				}
			}
		}
		const LANGID ui = ::GetUserDefaultUILanguage();
		return PRIMARYLANGID(ui) == LANG_CHINESE ? "CHINESE" : "ENGLISH";
	}

	std::string TranslationDir()
	{
		namespace fs = std::filesystem;
		fs::path p = "Data\\SKSE\\Plugins\\VictoryEncore\\Translations";
		if (fs::is_directory(p)) return p.string();
		p = "..\\Data\\SKSE\\Plugins\\VictoryEncore\\Translations";
		if (fs::is_directory(p)) return p.string();
		return {};
	}
}

namespace VE::I18n
{
	void LoadTranslations()
	{
		g_tables.clear();
		g_languages.clear();
		g_skyrimLanguage = DetectSkyrimLanguage();

		const auto dir = TranslationDir();
		if (!dir.empty()) {
			std::error_code ec;
			for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
				if (!it->is_regular_file(ec)) continue;
				if (Lower(it->path().extension().string()) != ".json") continue;
				const std::string name = it->path().stem().string();
				std::ifstream f(it->path());
				if (!f.is_open()) continue;
				auto& table = g_tables[name];
				std::string line;
				while (std::getline(f, line)) {
					std::string k, v;
					if (ReadJSONPair(line, k, v) && !v.empty()) {
						table[k] = v;
					}
				}
				if (Lower(name) != "english") {
					g_languages.push_back(name);
				}
			}
		}
		std::sort(g_languages.begin(), g_languages.end(), [](const std::string& a, const std::string& b) {
			return Lower(a) < Lower(b);
		});
		g_languages.push_back("English");

		const std::string& want = Settings::Get().menuLanguage;
		g_active = want.empty() ? g_skyrimLanguage : want;
		spdlog::info("[VictoryEncore] translations: {} file(s), skyrim='{}', active='{}'",
			g_tables.size(), g_skyrimLanguage, g_active);
	}

	const std::vector<std::string>& AvailableLanguages()
	{
		return g_languages;
	}

	const std::string& SkyrimLanguage()
	{
		return g_skyrimLanguage;
	}

	const char* ActiveLanguageName()
	{
		return g_active.c_str();
	}

	const char* T(Str a_key)
	{
		const auto idx = static_cast<int>(a_key);
		if (idx < 0 || idx >= static_cast<int>(Str::Count)) return "";
		const char* english = kEnglish[idx];
		auto exact = g_tables.find(g_active);
		if (exact != g_tables.end()) {
			if (const auto it = exact->second.find(english); it != exact->second.end() && !it->second.empty()) {
				return it->second.c_str();
			}
		}
		for (const auto& [name, table] : g_tables) {
			if (Lower(name) != Lower(g_active)) continue;
			if (const auto it = table.find(english); it != table.end() && !it->second.empty()) {
				return it->second.c_str();
			}
		}
		return english;
	}
}
