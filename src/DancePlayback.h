#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace RE
{
	class Actor;
	class TESObjectREFR;
}

namespace VE
{
	// Drives LDA:R (Dance Studio) dances through Open Animation Replacer.
	// The dance trigger conditions are owned by VictoryEncore: the plugin
	// registers the "VEDanceToken" custom OAR condition at kPostLoad and the
	// Dance Studio package configs reference it. No DanceStudioData.esl or
	// DanceStudio.dll involved:
	//   1. the active song token is published here (atomic snapshot)
	//   2. every dancer is registered in the participant snapshot
	//   3. per dancer: ClearConditionStateData + "IdleForceDefaultState"
	// The DS_* OAR submods then replace the vanilla mt_idle standing idle with
	// the full authored choreography while the conditions hold.
	// Every dancer is tracked independently: OAR can take several kicks to
	// evaluate the condition on a given actor, and a global "some clip was
	// clocked" flag used to stop retrying before partners got their clip.
	// Retries are bounded (per actor, early window only) because a mid-show
	// graph reset can deadlock hdtSMP64's TBB frame sync.
	struct DanceClockTarget
	{
		RE::NiPointer<RE::Actor> actor{};
		const void*              character{ nullptr };
	};

	class DancePlayback
	{
	public:
		static DancePlayback& Get();

		// True when Open Animation Replacer (the dance playback engine) runs.
		[[nodiscard]] static bool Available();

		void Start(const std::vector<RE::NiPointer<RE::Actor>>& a_performers, int a_token);
		// Keeps the VEDanceToken trigger snapshot alive and performs bounded
		// early retries for every dancer whose own graph has no clocked dance
		// clip yet.
		void Update(float a_delta,
			const std::vector<DanceClockTarget>& a_targets,
			bool a_reassert = true);
		void Stop();
		// Adds a partner pulled into the formation while the dance is already
		// running: joins the VEDanceToken participant snapshot and gets kicked
		// into the dance idle like the original cast.
		void AddPerformer(RE::Actor* a_actor, const void* a_character);
		// Re-assert the OAR dance idle on one actor.
		void KickIdle(RE::Actor* a_actor);

		[[nodiscard]] bool Active() const noexcept { return active; }
		[[nodiscard]] int  Token() const noexcept { return token; }

	private:
		void SetToken(int a_token);

		std::vector<RE::NiPointer<RE::Actor>> performers{};
		std::unordered_map<std::uint32_t, int> perActorRetries{};
		int                                   token{ 0 };
		bool                                  active{ false };
		bool                                  sawClips{ false };
		bool                                  allClockedLogged{ false };
		bool                                  retryWindowLogged{ false };
		float                                 elapsed{ 0.0f };
		float                                 retryTimer{ 0.0f };
	};

	// Thread-safe snapshot consumed by the VEDanceToken OAR condition, which
	// is evaluated on havok threads while the main thread mutates the show.
	namespace DanceTrigger
	{
		void Publish(int a_token, const std::vector<RE::NiPointer<RE::Actor>>& a_performers);
		[[nodiscard]] bool Matches(const RE::TESObjectREFR* a_refr, float a_token);
	}
}
