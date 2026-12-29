#pragma once

#include <string>
#include <vector>

namespace VE
{
	namespace I18n
	{
		enum class Str : int
		{
			LanguageHint,
			SkyrimLanguage,
			PlayerVictory,
			FollowerVictory,
			NpcVictory,
			DanceWithFollowers,
			DancePartners,
			NoFollowers,
			MusicList,
			SongWheel,
			SongWheelHint,
			DancePreview,
			PreviewDance,
			StopPreview,
			Count
		};

		// Cinemacam-compatible JSON translations: key = English string, value = localized string.
		void LoadTranslations();
		[[nodiscard]] const std::vector<std::string>& AvailableLanguages();
		[[nodiscard]] const std::string& SkyrimLanguage();
		[[nodiscard]] const char* ActiveLanguageName();
		[[nodiscard]] const char* T(Str a_key);
	}
}
