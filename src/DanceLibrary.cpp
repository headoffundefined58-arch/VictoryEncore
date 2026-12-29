#include "PCH.h"

#include "DanceLibrary.h"

#include <chrono>
#include <cstdint>
#include <fstream>
#include <random>
#include <sstream>
#include <string>

namespace
{
	constexpr const char* kCatalog = "Data\\SKSE\\Plugins\\VictoryEncore\\dances.txt";
	constexpr const char* kCatalogAlt = "..\\Data\\SKSE\\Plugins\\VictoryEncore\\dances.txt";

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
		spdlog::info("[VictoryEncore] dance catalog: {} songs", entries.size());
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
