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
		float    montageMinDuration{ 20.0f };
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
		std::string introSound{ "VE_IntroMusic" };
		std::string danceSound{ "VE_DanceMusic" };
		float    musicVolume{ 0.85f };
		float    introDuration{ 20.0f };
		float    danceDuration{ 12.0f };
		float    danceCycleDuration{ 12.0f };
		std::string danceEvent{};

		static void Load();
		static const Settings& Get();
	};
}
