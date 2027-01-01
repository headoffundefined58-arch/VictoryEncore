#pragma once

#include <string>
#include <unordered_map>
#include <unordered_set>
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
	// Like upstream, if the dance clips have not been generated ~1s after the
	// kick, the idle event is re-sent a limited number of times.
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
		// Guards dance priority against other animations stealing a dancer's
		// idle: if a live clocked dance clip disappears for a performer while
		// no intro kill replay is running, re-assert the OAR dance idle.
		void Update(float a_delta,
			const std::vector<DanceClockTarget>& a_targets,
			bool a_reassert = true);
		void Stop();
		// Re-assert the OAR dance idle on one actor (e.g. after a kill replay).
		void KickIdle(RE::Actor* a_actor);

		[[nodiscard]] bool Active() const noexcept { return active; }
		[[nodiscard]] int  Token() const noexcept { return token; }

	private:
		void SetToken(int a_token);

		std::vector<RE::NiPointer<RE::Actor>> performers{};
		int                                   token{ 0 };
		bool                                  active{ false };
		bool                                  sawClips{ false };
		float                                 elapsed{ 0.0f };
		float                                 retryTimer{ 0.0f };
		int                                   retriesLeft{ 0 };
		// Characters that have had a live clocked dance clip at least once
		// this session; only they are eligible for priority re-assert.
		std::unordered_set<const void*>       everClocked{};
		std::unordered_map<const void*, float> lastReassert{};
	};

	// Thread-safe snapshot consumed by the VEDanceToken OAR condition, which
	// is evaluated on havok threads while the main thread mutates the show.
	namespace DanceTrigger
	{
		void Publish(int a_token, const std::vector<RE::NiPointer<RE::Actor>>& a_performers);
		[[nodiscard]] bool Matches(const RE::TESObjectREFR* a_refr, float a_token);
	}
}
