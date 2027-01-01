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
			ManualCameraIdle,
			DanceAndMusic,
			SelectDance,
			DanceList,
			SelectMusic,
			MusicList,
			StopPreview,
			Volume,
			Troupe,
			MaxDancers,
			Dismiss,
			SaveFormation,
			LoadFormation,
			Position,
			PlacePosition,
			AssignCharacter,
			Dancer,
			OffsetY,
			OffsetX,
			Angle,
			StageSettings,
			UnequipWeapons,
			UnequipShield,
			UseTCL,
			ToggleAI,
			ToggleMenus,
			ToggleNotifications,
			DancersSuffix,
			FormationDefault,
			FormationSlot,
			CurrentSong,
			None,
			MenuTitle,
			RandomDanceVictory,
			UseCustomMusic,
			CustomMusicTrack,
			ActorManagementTitle,
			Performers,
			Empty,
			CurrentPositionAtStart,
			PlacedOnStage,
			SetPosition,
			ChangePosition,
			CameraAnchor,
			Unassign,
			ReplaceNPC,
			AssignNPC,
			AssignPlayer,
			BackToSetup,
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
