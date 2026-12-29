#pragma once

#include "MusicAnalyzer.h"

#include <string>
#include <vector>

namespace VE
{
	struct Settings;

	struct CatalogTrack
	{
		std::string name{};      // filename, e.g. showcase.wav / track_02.wav
		std::string path{};      // full/relative path used to read the WAV
		std::string edid{};      // SNDR editor ID played by BSAudioManager
		MusicCue    cue{};
		bool        playable{ false };
	};

	class MusicCatalog
	{
	public:
		static MusicCatalog& Get();

		// Scans the VictoryEncore sound folder and analyzes every PCM WAV.
		void Refresh(const Settings& a_cfg);

		[[nodiscard]] const std::vector<CatalogTrack>& Tracks() const noexcept { return tracks; }
		[[nodiscard]] const CatalogTrack* Find(const std::string& a_name) const;
		[[nodiscard]] std::size_t IndexOf(const std::string& a_name) const;

		// Selects a track and updates MusicAnalyzer::Get().Cue().
		const CatalogTrack* Select(const std::string& a_name, const Settings& a_cfg);

	private:
		std::vector<CatalogTrack> tracks{};
	};
}
