#pragma once

#include <string>
#include <vector>

namespace VE
{
	struct GoroshiSong
	{
		int                      token{ 0 };       // 1-based index in the catalog
		std::string              stem{};
		std::string              soundEditorID{};  // SNDR EDID for BSAudioManager
		std::string              markerEditorID{}; // SOUN EDID fallback (SDSC -> SNDR)
		std::string              title{};
		float                    duration{ 0.0f };
		std::vector<std::string> events{};         // ldaNNN, one per dancer slot
	};

	class GoroshiCatalog
	{
	public:
		static GoroshiCatalog& Get();
		void Load();
		[[nodiscard]] const std::vector<GoroshiSong>& Entries() const noexcept { return songs; }
		[[nodiscard]] const GoroshiSong* ByToken(int a_token) const noexcept;
		[[nodiscard]] const GoroshiSong* PickRandom(int a_excludeToken) const noexcept;
		[[nodiscard]] std::string EventFor(const GoroshiSong& a_song, std::size_t a_dancerIndex) const noexcept;

	private:
		std::vector<GoroshiSong> songs{};
	};
}
