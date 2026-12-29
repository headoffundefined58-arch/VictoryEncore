#pragma once

#include <string>

namespace VE
{
	struct Settings
	{
		bool     enabled{ true };
		int      encoreKey{ 0x79 };          // VK_F10
		float    encoreWindow{ 3.0f };
		float    victoryDelay{ 1.2f };
		float    enemySearchRadius{ 12000.0f };
		int      minKills{ 1 };
		bool     includeFollowers{ true };
		bool     killerVictoryShowcase{ true };
		int      menuLanguage{ 0 };          // 0 = system UI, 1 = CHINESE, 2 = ENGLISH
		float    introDuration{ 20.0f };     // fallback intro end / dance start (s)
		bool     autoDetectIntro{ true };    // detect intro end from the WAV itself
		float    introMin{ 3.0f };
		float    introMax{ 60.0f };
		bool     autoBPM{ true };
		float    killSegmentDuration{ 2.2f };
		bool     segmentTransitions{ true };
		float    bpm{ 120.0f };
		float    beatShakeStrength{ 0.35f };
		float    dollyZoomStrength{ 1.0f };
		float    cameraOrbitSpeed{ 18.0f };
		float    stageLightR{ 0.72f };
		float    stageLightG{ 0.20f };
		float    stageLightB{ 0.95f };
		float    stageLightIntensity{ 2.5f };
		bool     useCorpseTarget{ false };
		std::string musicSound{ "VE_ShowcaseMusic" };
		std::string musicFile{ "Data\\Sound\\SFX\\VictoryEncore\\showcase.wav" };
		std::string musicTrack{};            // selected wav filename; empty = default showcase.wav
		float    musicDuration{ 32.0f };
		float    musicVolume{ 0.85f };
		bool     useCatalogDance{ true };
		int      danceToken{ 0 };            // 0 = random dance each victory
		std::string danceEvent{};

		static void Load();
		static void Save();
		static const Settings& Get();
		static Settings& Mutable();
	};
}
