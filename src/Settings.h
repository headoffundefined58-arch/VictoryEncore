#pragma once

#include <string>
#include <vector>

namespace VE
{
	struct Settings
	{
		// User-facing switches (SMF menu, auto-saved).
		bool                     playerVictory{ true };
		bool                     followerVictory{ true };
		bool                     npcVictory{ true };
		bool                     addPartners{ true };
		std::vector<std::string> dancePartners{};
		std::string              menuLanguage{};
		int                      musicVolumePct{ 85 }; // 0..100, step 5 via numpad +/- (hidden from menu)
		int                      danceToken{ 0 }; // 0 = random LDA:R song

		[[nodiscard]] float VolumeRatio() const noexcept { return static_cast<float>(musicVolumePct) / 100.0f; }

		// Engine parameters (INI).
		float       victoryDelay{ 1.2f };
		float       enemySearchRadius{ 12000.0f };
		int         minKills{ 1 };
		float       killSegmentDuration{ 2.2f };
		bool        finisherPriority{ true };
		bool        useCorpseTarget{ false };
		float       manualCameraIdleTimeout{ 4.0f };
		float       cameraOrbitSpeed{ 18.0f };
		std::string ldaRoot{
			"Data\\meshes\\actors\\character\\animations\\OpenAnimationReplacer\\Dance Studio" };

		static void Load();
		static void Save();
		static const Settings& Get();
		static Settings& Mutable();
	};
}
