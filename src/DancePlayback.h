#pragma once

#include <string>
#include <vector>

namespace RE
{
	class Actor;
	class TESFaction;
	class TESGlobal;
}

namespace VE
{
	// Drives LDA:R (Dance Studio) dances through Open Animation Replacer,
	// replicating the upstream session bootstrap exactly:
	//   1. DanceStudioSelectedSong (GLOB 0x800 of DanceStudioData.esl) = song token
	//   2. every dancer joins the DanceStudioParticipants faction (FACT 0x802)
	//   3. per dancer: ClearConditionStateData + "IdleForceDefaultState"
	// The DS_* OAR submods then replace the vanilla mt_idle standing idle with
	// the full authored choreography while the conditions hold.
	// Like upstream, if the dance clips have not been generated ~1s after the
	// kick, the idle event is re-sent a limited number of times.
	class DancePlayback
	{
	public:
		static DancePlayback& Get();

		void ResolveForms();
		[[nodiscard]] bool Available() const noexcept { return songGlobal && faction; }

		void Start(const std::vector<RE::NiPointer<RE::Actor>>& a_performers, int a_token);
		void Update(float a_delta);
		void Stop();

		[[nodiscard]] bool Active() const noexcept { return active; }
		[[nodiscard]] int  Token() const noexcept { return token; }

	private:
		void KickIdle(RE::Actor* a_actor);
		void SetToken(int a_token);

		RE::TESGlobal*                        songGlobal{ nullptr };
		RE::TESFaction*                       faction{ nullptr };
		std::vector<RE::NiPointer<RE::Actor>> performers{};
		int                                   token{ 0 };
		bool                                  active{ false };
		bool                                  sawClips{ false };
		float                                 elapsed{ 0.0f };
		float                                 retryTimer{ 0.0f };
		int                                   retriesLeft{ 0 };
	};
}
