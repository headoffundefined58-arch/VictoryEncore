#pragma once

#include <string>
#include <vector>

namespace VE
{
	namespace I18n
	{
		enum class Str : int
		{
			SkyrimLanguage,
			PlayerVictory,
			FollowerVictory,
			NpcVictory,
			AddPartners,
			NoFollowers,
			DanceAndMusic,
			SelectDance,
			DanceList,
			Volume,
			Troupe,
			MaxDancers,
			StageSettings,
			UnequipWeapons,
			UnequipShield,
			None,
			MenuTitle,
			RandomDanceVictory,
			UseCustomMusic,
			CustomMusicTrack,
			DefaultMusic,
			ClassicTag,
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
