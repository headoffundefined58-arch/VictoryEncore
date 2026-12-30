#pragma once

#include "DanceLibrary.h"
#include "MusicAnalyzer.h"

#include <vector>

namespace RE
{
	class Actor;
	class TESGlobal;
}

namespace VE
{
	// Drives the installed Goroshi "Let's Dance Again" FNIS clips as a self-contained
	// playback session: selects an ldaNNN entry, fires its animation-graph event,
	// keeps the dance alive for the song's body, and restores the actor cleanly.
	class DancePlayback
	{
	public:
		static DancePlayback& Get();

		void ResolveForms();
		void Start(const std::vector<RE::NiPointer<RE::Actor>>& a_performers,
			const DanceEntry& a_entry, float a_duration);
		void Update(float a_delta);
		void OnSection(MusicSectionType a_section);
		void Stop();

		[[nodiscard]] bool        IsActive() const noexcept { return active; }
		[[nodiscard]] int         ActiveToken() const noexcept { return activeEntry ? activeEntry->token : 0; }
		[[nodiscard]] const DanceEntry* ActiveEntry() const noexcept { return activeEntry; }

	private:
		void Fire();
		void SetOarBridge(bool a_on, int a_token);

		bool                                 active{ false };
		bool                                 outro{ false };
		float                                elapsed{ 0.0f };
		float                                duration{ 0.0f };
		float                                reapplyTimer{ 0.0f };
		int                                  bootstrapLeft{ 0 };
		const DanceEntry*                    activeEntry{ nullptr };
		std::vector<RE::NiPointer<RE::Actor>> performers{};

		RE::TESGlobal*                       danceTokenGlobal{ nullptr };
	};
}
