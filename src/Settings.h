#pragma once

#include <string>
#include <vector>

namespace VE
{
	struct Settings
	{
		// User-facing settlement switches (SMF menu).
		bool        playerVictory{ true };
		bool        followerVictory{ true };
		bool        npcVictory{ true };
		bool        danceWithFollowers{ true };
		std::vector<std::string> dancePartners{};  // follower names chosen to dance along
		bool        songWheel{ false };            // long-press Space wheel song picker (off by default)
		std::string menuLanguage{};                // empty = Skyrim's language; else translation file stem
		std::string musicTrack{};                  // selected wav filename; empty = showcase.wav

		// Engine parameters (INI only, intentionally not exposed in the SMF menu).
		int         encoreKey{ 0x79 };             // VK_F10
		float       encoreWindow{ 3.0f };
		float       victoryDelay{ 1.2f };
		float       enemySearchRadius{ 12000.0f };
		int         minKills{ 1 };
		float       introDuration{ 20.0f };
		bool        autoDetectIntro{ true };
		float       introMin{ 3.0f };
		float       introMax{ 60.0f };
		bool        autoBPM{ true };
		float       killSegmentDuration{ 2.2f };
		bool        segmentTransitions{ true };
		float       bpm{ 120.0f };
		float       beatShakeStrength{ 0.35f };
		float       dollyZoomStrength{ 1.0f };
		float       cameraOrbitSpeed{ 18.0f };
		float       stageLightR{ 0.72f };
		float       stageLightG{ 0.20f };
		float       stageLightB{ 0.95f };
		float       stageLightIntensity{ 2.5f };
		bool        useCorpseTarget{ false };
		std::string musicSound{ "VE_ShowcaseMusic" };
		std::string musicFile{ "Data\\Sound\\SFX\\VictoryEncore\\showcase.wav" };
		float       musicDuration{ 32.0f };
		float       musicVolume{ 0.85f };
		bool        useCatalogDance{ true };
		int         danceToken{ 0 };
		std::string danceEvent{};

		static void Load();
		static void Save();
		static const Settings& Get();
		static Settings& Mutable();
	};
}
