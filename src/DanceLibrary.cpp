#include "PCH.h"

#include "DanceLibrary.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>
#include <string>

namespace
{
	constexpr const char* kCatalog = "Data\\SKSE\\Plugins\\VictoryEncore\\dances.txt";
	constexpr const char* kCatalogAlt = "..\\Data\\SKSE\\Plugins\\VictoryEncore\\dances.txt";
	constexpr const char* kLdaStudioRel =
		"Data\\meshes\\actors\\character\\animations\\OpenAnimationReplacer\\Dance Studio";

	std::vector<std::string> Split(const std::string& a_line, char a_sep)
	{
		std::vector<std::string> out;
		std::istringstream ss(a_line);
		std::string part;
		while (std::getline(ss, part, a_sep)) {
			if (!part.empty() && part.back() == '\r') {
				part.pop_back();
			}
			out.push_back(part);
		}
		return out;
	}

	void AppendUTF8(std::string& a_out, std::uint32_t a_cp)
	{
		if (a_cp <= 0x7F) {
			a_out += static_cast<char>(a_cp);
		} else if (a_cp <= 0x7FF) {
			a_out += static_cast<char>(0xC0 | (a_cp >> 6));
			a_out += static_cast<char>(0x80 | (a_cp & 0x3F));
		} else if (a_cp <= 0xFFFF) {
			a_out += static_cast<char>(0xE0 | (a_cp >> 12));
			a_out += static_cast<char>(0x80 | ((a_cp >> 6) & 0x3F));
			a_out += static_cast<char>(0x80 | (a_cp & 0x3F));
		} else {
			a_out += static_cast<char>(0xF0 | (a_cp >> 18));
			a_out += static_cast<char>(0x80 | ((a_cp >> 12) & 0x3F));
			a_out += static_cast<char>(0x80 | ((a_cp >> 6) & 0x3F));
			a_out += static_cast<char>(0x80 | (a_cp & 0x3F));
		}
	}

	std::string DecodeJSONString(const std::string& a_in)
	{
		std::string out;
		for (std::size_t i = 0; i < a_in.size(); ++i) {
			if (a_in[i] == '\\' && i + 1 < a_in.size()) {
				const char c = a_in[++i];
				if (c == 'u' && i + 4 < a_in.size()) {
					const auto hex = [](char ch) -> std::uint32_t {
						if (ch >= '0' && ch <= '9') return static_cast<std::uint32_t>(ch - '0');
						if (ch >= 'a' && ch <= 'f') return static_cast<std::uint32_t>(ch - 'a' + 10);
						if (ch >= 'A' && ch <= 'F') return static_cast<std::uint32_t>(ch - 'A' + 10);
						return 0;
					};
					std::uint32_t cp = (hex(a_in[i + 1]) << 12) | (hex(a_in[i + 2]) << 8) |
					                   (hex(a_in[i + 3]) << 4) | hex(a_in[i + 4]);
					i += 4;
					if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < a_in.size() &&
						a_in[i + 1] == '\\' && a_in[i + 2] == 'u') {
						const std::uint32_t low = (hex(a_in[i + 3]) << 12) | (hex(a_in[i + 4]) << 8) |
						                          (hex(a_in[i + 5]) << 4) | hex(a_in[i + 6]);
						if (low >= 0xDC00 && low <= 0xDFFF) {
							cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
							i += 6;
						}
					}
					AppendUTF8(out, cp);
				} else if (c == 'n') out += '\n';
				else if (c == 't') out += '\t';
				else if (c == 'r') out += '\r';
				else out += c;
			} else {
				out += a_in[i];
			}
		}
		return out;
	}

	std::string JSONString(const std::string& a_text, const char* a_key)
	{
		const std::string quoted = std::string("\"") + a_key + "\"";
		const auto pos = a_text.find(quoted);
		if (pos == std::string::npos) return {};
		const auto colon = a_text.find(':', pos + quoted.size());
		if (colon == std::string::npos) return {};
		const auto start = a_text.find('"', colon + 1);
		if (start == std::string::npos) return {};
		std::string raw;
		for (std::size_t i = start + 1; i < a_text.size(); ++i) {
			if (a_text[i] == '\\' && i + 1 < a_text.size()) {
				raw += a_text[i];
				raw += a_text[i + 1];
				++i;
			} else if (a_text[i] == '"') {
				break;
			} else {
				raw += a_text[i];
			}
		}
		return DecodeJSONString(raw);
	}

	float JSONNumber(const std::string& a_text, const char* a_key, float a_default)
	{
		const std::string quoted = std::string("\"") + a_key + "\"";
		const auto pos = a_text.find(quoted);
		if (pos == std::string::npos) return a_default;
		const auto colon = a_text.find(':', pos + quoted.size());
		if (colon == std::string::npos) return a_default;
		try {
			return std::stof(a_text.substr(colon + 1));
		} catch (...) {
			return a_default;
		}
	}
}

namespace VE
{
	DanceLibrary& DanceLibrary::Get()
	{
		static DanceLibrary instance;
		return instance;
	}

	void DanceLibrary::Load()
	{
		entries.clear();
		namespace fs = std::filesystem;
		fs::path studio;
		{
			std::error_code ec;
			fs::path p{ kLdaStudioRel };
			if (fs::is_directory(p, ec)) {
				studio = p;
			} else {
				p = fs::path("..") / kLdaStudioRel;
				if (fs::is_directory(p, ec)) {
					studio = p;
				}
			}
		}

		if (!studio.empty()) {
			std::error_code ec;
			for (fs::directory_iterator it(studio, ec), end; !ec && it != end; it.increment(ec)) {
				if (!it->is_directory(ec)) continue;
				const std::string dirName = it->path().filename().string();
				if (dirName.rfind("DS_", 0) != 0) continue;
				const auto songPath = it->path() / "song.json";
				std::ifstream sj(songPath);
				if (!sj.is_open()) continue;
				const std::string text((std::istreambuf_iterator<char>(sj)),
					std::istreambuf_iterator<char>());

				DanceEntry e;
				e.token = static_cast<int>(JSONNumber(text, "token", 0.0f));
				e.title = JSONString(text, "title");
				e.duration = JSONNumber(text, "duration", 0.0f);
				e.submod = JSONString(text, "oarSubmod");
				if (e.token <= 0) {
					try {
						e.token = std::stoi(dirName.substr(3));
					} catch (...) {
						continue;
					}
				}
				if (e.title.empty()) {
					const auto dash = dirName.find(" - ");
					e.title = dash == std::string::npos ? dirName : dirName.substr(dash + 3);
				}
				if (e.submod.empty()) {
					e.submod = "DS_" + std::to_string(e.token);
				}
				entries.push_back(std::move(e));
			}
			std::sort(entries.begin(), entries.end(), [](const DanceEntry& a, const DanceEntry& b) {
				return a.token < b.token;
			});
			spdlog::info("[VictoryEncore] LDA dance studio: {} dances from '{}'",
				entries.size(), studio.string());
			return;
		}

		// Fallback: catalog exported from the LDA / Shake More packs.
		std::ifstream f(kCatalog);
		if (!f.is_open()) {
			f.open(kCatalogAlt);
		}
		if (!f.is_open()) {
			spdlog::warn("[VictoryEncore] dance catalog not found: {}", kCatalog);
			return;
		}
		std::string line;
		while (std::getline(f, line)) {
			if (!line.empty() && line.back() == '\r') {
				line.pop_back();
			}
			if (line.empty() || line[0] == '#' || line[0] == ';') {
				continue;
			}
			const auto cols = Split(line, '|');
			if (cols.size() < 4) {
				continue;
			}
			try {
				DanceEntry e;
				e.token = std::stoi(cols[0]);
				e.title = cols[1];
				e.duration = std::stof(cols[2]);
				e.submod = cols[3];
				if (e.token > 0) {
					entries.push_back(std::move(e));
				}
			} catch (...) {
				continue;
			}
		}
		spdlog::info("[VictoryEncore] dance catalog fallback: {} dances", entries.size());
	}

	const DanceEntry* DanceLibrary::ByToken(int a_token) const
	{
		for (const auto& e : entries) {
			if (e.token == a_token) {
				return &e;
			}
		}
		return nullptr;
	}

	const DanceEntry* DanceLibrary::PickSequential(std::size_t& a_cursor) const
	{
		if (entries.empty()) {
			return nullptr;
		}
		const auto* e = &entries[a_cursor % entries.size()];
		++a_cursor;
		return e;
	}

	const DanceEntry* DanceLibrary::PickRandom(int a_excludeToken) const
	{
		if (entries.empty()) {
			return nullptr;
		}
		if (entries.size() == 1) {
			return &entries.front();
		}
		static std::mt19937 rng{ static_cast<std::uint32_t>(
			std::chrono::steady_clock::now().time_since_epoch().count()) };
		std::uniform_int_distribution<std::size_t> dist(0, entries.size() - 1);
		for (int attempt = 0; attempt < 16; ++attempt) {
			const auto* e = &entries[dist(rng)];
			if (e->token != a_excludeToken) {
				return e;
			}
		}
		return &entries[dist(rng)];
	}
}
