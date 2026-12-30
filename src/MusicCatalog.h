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
		std::string path{};      // relative path used to read the WAV
		std::string edid{};      // SNDR editor ID played by BSAudioManager
		MusicCue    cue{};       // audio-derived intro end / duration / BPM
		bool        playable{ false };
	};

	class MusicCatalog
	{
	public:
		static MusicCatalog& Get();

		// Scans the VictoryEncore sound folder and analyzes every PCM WAV.
		// Never writes, renames or deletes any music file.
		void Refresh(const Settings& a_cfg);

		[[nodiscard]] const std::vector<CatalogTrack>& Tracks() const noexcept { return tracks; }
		[[nodiscard]] const CatalogTrack* Find(const std::string& a_name) const;
		[[nodiscard]] std::size_t IndexOf(const std::string& a_name) const;
		[[nodiscard]] const CatalogTrack* PickRandomPlayable() const;

		// Selects a playable track and updates MusicAnalyzer::Get().Cue().
		const CatalogTrack* Select(const std::string& a_name);

	private:
		std::vector<CatalogTrack> tracks{};
	};
}
