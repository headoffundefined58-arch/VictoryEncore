#pragma once

#include "OARAnimations.h"

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace VE
{
	// Drives the LDA:R OAR dance hkx from the same audio clock as music.wav.
	// LDA:R's own runtime hooks hkbClipGenerator::Update/Deactivate/Generate
	// for this purpose; VictoryEncore chains the same vtable slots.
	class LDAAnimationClock
	{
	public:
		static LDAAnimationClock& Get();

		void SetOAR(OAR_API::Animations::IAnimationsInterface* a_oar) noexcept;
		bool Install();
		void Start(std::uint64_t a_epoch, std::vector<const void*> a_characters,
			std::string a_submod, double a_duration);
		void SetSeconds(double a_seconds);
		void Stop();
		[[nodiscard]] bool Active() const noexcept;

		// Number of dance clips clocked since the last Start() — the "did the
		// replacement actually take hold" signal used by DancePlayback's retry.
		[[nodiscard]] std::uint32_t ClockedCount() const noexcept;

		// Character instances currently driving a live clocked dance clip.
		// Used to detect a dancer whose idle was stolen by another animation
		// (higher graph priority / random idle / combat state) and re-assert.
		[[nodiscard]] std::unordered_set<const void*> ClockedCharacters() const;

		// Lazily resolves and returns the OAR Animations API (may be null).
		[[nodiscard]] OAR_API::Animations::IAnimationsInterface* OARApi();

	private:
		LDAAnimationClock() = default;
		LDAAnimationClock(const LDAAnimationClock&) = delete;
		LDAAnimationClock& operator=(const LDAAnimationClock&) = delete;
	};
}
