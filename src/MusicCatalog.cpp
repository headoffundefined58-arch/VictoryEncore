#include "PCH.h"

#include "MusicCatalog.h"
#include "Settings.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <random>
#include <filesystem>
#include <regex>
#include <set>
#include <string>

namespace
{
	std::string Lower(std::string a_value)
	{
		std::transform(a_value.begin(), a_value.end(), a_value.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return a_value;
	}

	std::string SanitizeEDID(const std::string& a_stem)
	{
		std::string out;
		for (char c : a_stem) {
			if (std::isalnum(static_cast<unsigned char>(c))) {
				out += c;
			} else {
				out += '_';
			}
		}
		return out;
	}

	std::set<std::string> KnownMusicEDIDs()
	{
		std::set<std::string> out{ "VE_ShowcaseMusic" };
		auto* dh = RE::TESDataHandler::GetSingleton();
		if (!dh) {
			return out;
		}
		for (const auto* form : dh->GetFormArray<RE::BGSSoundDescriptorForm>()) {
			if (!form) {
				continue;
			}
			const char* edid = form->GetFormEditorID();
			if (edid && (std::strncmp(edid, "VE_Music_", 9) == 0 ||
			             std::strncmp(edid, "VE_Track_", 9) == 0)) {
				out.insert(edid);
			}
		}
		return out;
	}

	std::string ResolveEDID(const std::string& a_name, const std::set<std::string>& a_edids)
	{
		const std::string low = Lower(a_name);
		if (low == "showcase.wav") {
			return "VE_ShowcaseMusic";
		}
		static const std::regex kSlot(R"(^track_([0-9]{1,3})\.wav$)", std::regex::icase);
		std::smatch m;
		if (std::regex_match(a_name, m, kSlot)) {
			std::string num = m[1].str();
			if (num.size() < 2) {
				num = "0" + num;
			}
			const std::string edid = "VE_Music_" + num;
			if (a_edids.count(edid)) {
				return edid;
			}
		}
		const auto dot = a_name.find_last_of('.');
		const std::string stem = dot == std::string::npos ? a_name : a_name.substr(0, dot);
		const std::string custom = "VE_Music_" + SanitizeEDID(stem);
		return a_edids.count(custom) ? custom : std::string{};
	}
}

namespace VE
{
	MusicCatalog& MusicCatalog::Get()
	{
		static MusicCatalog instance;
		return instance;
	}

	void MusicCatalog::Refresh(const Settings& a_cfg)
	{
		tracks.clear();
		const std::filesystem::path dir =
			std::filesystem::path(a_cfg.musicFile).parent_path().empty()
				? std::filesystem::path("Data\\Sound\\SFX\\VictoryEncore")
				: std::filesystem::path(a_cfg.musicFile).parent_path();

		std::error_code ec;
		if (!std::filesystem::is_directory(dir, ec)) {
			spdlog::warn("[VictoryEncore] music folder not found: {}", dir.string());
			return;
		}
		const auto edids = KnownMusicEDIDs();

		std::vector<std::string> names;
		for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
			if (!it->is_regular_file(ec)) {
				continue;
			}
			const auto ext = Lower(it->path().extension().string());
			if (ext != ".wav") {
				continue;
			}
			names.push_back(it->path().filename().string());
		}
		std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) {
			if (Lower(a) == "showcase.wav") return true;
			if (Lower(b) == "showcase.wav") return false;
			return Lower(a) < Lower(b);
		});

		for (const auto& name : names) {
			CatalogTrack t;
			t.name = name;
			t.path = (dir / name).string();
			t.edid = ResolveEDID(name, edids);
			MusicAnalyzer::Get().Analyze(t.path, t.edid);
			t.cue = MusicAnalyzer::Get().Cue();
			// Only tracks with a matching SNDR in VictoryEncore.esl and a real
			// audio-derived transition are eligible for playback.
			t.playable = !t.edid.empty() && t.cue.detected;
			if (!t.edid.empty() && !t.cue.detected) {
				spdlog::warn("[VictoryEncore] cannot analyze '{}'; skipping", name);
			} else if (t.edid.empty()) {
				spdlog::warn("[VictoryEncore] no SNDR for '{}'; add it to VictoryEncore.esl", name);
			}
			tracks.push_back(std::move(t));
		}
		spdlog::info("[VictoryEncore] music catalog: {} WAV(s), {} playable",
			tracks.size(), std::count_if(tracks.begin(), tracks.end(),
				[](const CatalogTrack& t) { return t.playable; }));
	}

	const CatalogTrack* MusicCatalog::Find(const std::string& a_name) const
	{
		const std::string low = Lower(a_name);
		for (const auto& t : tracks) {
			if (Lower(t.name) == low) {
				return &t;
			}
		}
		return nullptr;
	}

	std::size_t MusicCatalog::IndexOf(const std::string& a_name) const
	{
		const std::string low = Lower(a_name);
		for (std::size_t i = 0; i < tracks.size(); ++i) {
			if (Lower(tracks[i].name) == low) {
				return i;
			}
		}
		return 0;
	}

	const CatalogTrack* MusicCatalog::Select(const std::string& a_name)
	{
		const auto* found = Find(a_name);
		if (found && found->playable) {
			MusicAnalyzer::Get().SetCue(found->cue);
			return found;
		}
		for (const auto& t : tracks) {
			if (t.playable) {
				MusicAnalyzer::Get().SetCue(t.cue);
				return &t;
			}
		}
		MusicAnalyzer::Get().SetCue(MusicCue{});
		return nullptr;
	}

	const CatalogTrack* MusicCatalog::PickRandomPlayable() const
	{
		std::vector<const CatalogTrack*> candidates;
		for (const auto& t : tracks) {
			if (t.playable) {
				candidates.push_back(&t);
			}
		}
		if (candidates.empty()) {
			return nullptr;
		}
		if (candidates.size() == 1) {
			return candidates.front();
		}
		static std::mt19937 rng{ static_cast<std::uint32_t>(
			std::chrono::steady_clock::now().time_since_epoch().count()) };
		std::uniform_int_distribution<std::size_t> dist(0, candidates.size() - 1);
		return candidates[dist(rng)];
	}
}
