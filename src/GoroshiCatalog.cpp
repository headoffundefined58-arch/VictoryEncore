#include "PCH.h"

#include "GoroshiCatalog.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>

namespace
{
	constexpr const char* kSongsFile = "Data\\SKSE\\Plugins\\VictoryEncore\\songs.txt";
	constexpr const char* kSongsFileAlt = "..\\Data\\SKSE\\Plugins\\VictoryEncore\\songs.txt";

	std::filesystem::path ResolveSongsFile()
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		fs::path p{ kSongsFile };
		if (fs::is_regular_file(p, ec)) return p;
		p = fs::path{ kSongsFileAlt };
		if (fs::is_regular_file(p, ec)) return p;
		return {};
	}
}

namespace VE
{
	GoroshiCatalog& GoroshiCatalog::Get()
	{
		static GoroshiCatalog instance;
		return instance;
	}

	void GoroshiCatalog::Load()
	{
		songs.clear();
		const auto path = ResolveSongsFile();
		if (path.empty()) {
			spdlog::warn("[VictoryEncore] Goroshi song catalog not found: {}", kSongsFile);
			return;
		}
		std::ifstream f(path);
		if (!f.is_open()) return;
		std::string line;
		while (std::getline(f, line)) {
			if (!line.empty() && line.back() == '\r') line.pop_back();
			if (line.empty() || line.front() == '#') continue;
			std::istringstream ss(line);
			VE::GoroshiSong song;
			std::string events;
			if (!std::getline(ss, song.stem, '|') ||
				!std::getline(ss, song.soundEditorID, '|') ||
				!std::getline(ss, song.title, '|') ||
				!std::getline(ss, line, '|') ||
				!std::getline(ss, events, '|')) {
				continue;
			}
			try {
				song.duration = std::stof(line);
			} catch (...) {
				continue;
			}
			std::getline(ss, song.markerEditorID, '|');
			if (song.soundEditorID.empty() || song.title.empty() || song.duration <= 0.0f) continue;
			std::istringstream es(events);
			std::string ev;
			while (std::getline(es, ev, ',')) {
				if (!ev.empty()) song.events.push_back(ev);
			}
			if (song.events.empty()) continue;
			song.token = static_cast<int>(songs.size()) + 1;
			songs.push_back(std::move(song));
		}
		spdlog::info("[VictoryEncore] Goroshi dance/music catalog: {} songs from '{}'",
			songs.size(), path.string());
	}

	const GoroshiSong* GoroshiCatalog::ByToken(int a_token) const noexcept
	{
		if (a_token < 1 || static_cast<std::size_t>(a_token) > songs.size()) return nullptr;
		return &songs[static_cast<std::size_t>(a_token - 1)];
	}

	const GoroshiSong* GoroshiCatalog::PickRandom(int a_excludeToken) const noexcept
	{
		if (songs.empty()) return nullptr;
		if (songs.size() == 1) return &songs.front();
		static thread_local std::mt19937 rng{ std::random_device{}() };
		std::uniform_int_distribution<std::size_t> dist(0, songs.size() - 1);
		for (int attempt = 0; attempt < 16; ++attempt) {
			auto* s = &songs[dist(rng)];
			if (s->token != a_excludeToken) return s;
		}
		return &songs[dist(rng)];
	}

	std::string GoroshiCatalog::EventFor(const GoroshiSong& a_song,
		std::size_t a_dancerIndex) const noexcept
	{
		if (a_song.events.empty()) return {};
		return a_song.events[a_dancerIndex % a_song.events.size()];
	}
}
