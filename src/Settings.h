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
		float    introDuration{ 20.0f };          // intro end / dance start (s)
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
		float    musicDuration{ 32.0f };          // full single track length (s)
		float    musicVolume{ 0.85f };
		bool     useCatalogDance{ true };         // use ported OAR dance animations
		int      danceToken{ 0 };                 // 0 = rotate through catalog
		std::string danceEvent{};

		static void Load();
		static const Settings& Get();
	};
}
