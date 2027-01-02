#pragma once

#include <array>
#include <string>
#include <vector>

namespace VE
{
	struct DancerOffset
	{
		float x{ 0.0f };
		float y{ 0.0f };
		float angle{ 0.0f };
	};

	struct Settings
	{
		static constexpr std::size_t kMaxDancerSlots = 10;
		static constexpr std::size_t kFormationSlots = 4;

		// User-facing switches (SMF menu, auto-saved).
		bool                     playerVictory{ true };
		bool                     followerVictory{ true };
		bool                     npcVictory{ true };
		bool                     addPartners{ true };
		std::vector<std::string> dancePartners{};
		std::string              menuLanguage{};
		int                      musicVolumePct{ 85 }; // 0..100, step 5 via numpad +/- (hidden from menu)
		int                      danceToken{ 0 };      // 0 = random LDA:R song
		// Victory encore defaults: a random dance starts on victory. Both
		// can be turned off in the settings page.
		bool                     randomDanceOnVictory{ true };
		// Play a user-provided WAV from Data\Sound\SFX\VictoryEncore instead
		// of the dance package's own music.wav.
		bool                     useCustomMusic{ false };
		std::string              customMusicFile{};    // filename inside the music folder; empty = random
		// Detect each song's intro length from the audio and match the intro
		// replay to it; fall back to introReplaySeconds when not detected.
		bool                     detectSongIntro{ true };

		// Standalone preview hotkeys (INI, LDA:R-style; Windows VK codes,
		// 0 = disabled). Insert toggles preview; Left/Right switch dances
		// while previewing.
		// All keyboard shortcuts removed: the showcase is event-driven only
		// (victory triggers), dance selection and preview live in the SKSE menu.

		// Troupe / stage settings (SMF menu).
		int                                         maxDancers{ 10 };
		bool                                        unequipWeapons{ true };
		bool                                        unequipShield{ true };
		bool                                        useTCL{ false };
		bool                                        toggleAI{ true };
		bool                                        toggleMenus{ false };
		bool                                        toggleNotifications{ false };
		std::array<DancerOffset, kMaxDancerSlots>   formation{};
		std::array<std::array<DancerOffset, kMaxDancerSlots>, kFormationSlots> savedFormations{};
		int                                         formationSlot{ 0 };

		[[nodiscard]] float VolumeRatio() const noexcept { return static_cast<float>(musicVolumePct) / 100.0f; }

		// Engine parameters (INI).
		float       victoryDelay{ 1.2f };
		float       enemySearchRadius{ 12000.0f };
		int         minKills{ 1 };
		// Victory encore trigger tuning: a routine skirmish (few enemies)
		// must NOT start the encore. Normal victory needs at least
		// victoryMinEnemies engaged hostiles; defeating a "powerful" unit
		// (level >= player level + strongEnemyLevelGap) qualifies regardless
		// of the enemy count. 0 disables the powerful-unit rule.
		int         victoryMinEnemies{ 4 };
		int         strongEnemyLevelGap{ 10 };
		float       killSegmentDuration{ 2.2f };
		bool        finisherPriority{ true };
		bool        useCorpseTarget{ false };
		float       introReplaySeconds{ 6.0f };
		// Camera is never taken over: dancing is treated as vanilla idle so
		// Skyrim's idle camera / Cinemacam's "Start When Idle" cinematic mode
		// runs untouched.
		std::string ldaRoot{
			"Data\\meshes\\actors\\character\\animations\\OpenAnimationReplacer\\Dance Studio" };

		static void Load();
		static void Save();
		static const Settings& Get();
		static Settings& Mutable();
	};
}
