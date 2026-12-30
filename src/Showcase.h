#pragma once

#include "MusicAnalyzer.h"
#include "Settings.h"

#include <array>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace VE
{
	class AnimEventSink;
	class DeathEventSink;

	class Showcase
	{
	public:
		static Showcase& Get();

		void RecordAction(const char* a_event, RE::Actor* a_performer);
		void NotifyFollowerKill(RE::Actor* a_follower);
		[[nodiscard]] bool ShouldCaptureFrom(RE::Actor* a_actor) const;
		[[nodiscard]] std::vector<std::string> GetFollowerNames() const;
		void Initialize();
		void Reset();
		void OnSettingsChanged();
		void StartNPCShowcase(RE::Actor* a_killer);
		void PreviewDance(int a_token);
		void StopPreview();
		[[nodiscard]] bool IsPreviewing() const noexcept { return previewMode; }
		[[nodiscard]] int PreviewToken() const noexcept { return previewToken; }
		void OnFrame(float a_delta);
		void OnCameraUpdate(float a_delta);

	private:
		enum class Phase
		{
			kIdle,
			kMontage,
			kDance,
			kFadeOut,
		};

		struct SavedBone
		{
			RE::NiPoint3  translate;
			RE::NiMatrix3 rotate;
		};

		struct CapturedAction
		{
			std::string                 event{};
			RE::NiPointer<RE::Actor>    performer{};
			// Actor whose animation graph actually emitted the event. For
			// killmoves this is the victim, so replay must target the holder.
			RE::NiPointer<RE::Actor>    holder{};
			float                       timestamp{ 0.0f };
			bool                        finisher{ false };
		};

		Phase                                phase{ Phase::kIdle };
		float                                clock{ 0.0f };
		float                                phaseTime{ 0.0f };
		float                                montageTime{ 0.0f };
		float                                musicTimer{ 0.0f };
		float                                segmentDuration{ 2.2f };

		bool                                 wasInCombat{ false };
		bool                                 followerWasInCombat{ false };
		bool                                 victoryArmed{ false };
		bool                                 followerVictoryArmed{ false };
		float                                combatEndTimer{ 0.0f };
		float                                followerCombatEndTimer{ 0.0f };
		int                                  killCount{ 0 };
		int                                  followerKillCount{ 0 };
		std::vector<RE::NiPointer<RE::Actor>> roster{};
		std::vector<CapturedAction>          captured{};
		RE::NiPointer<RE::Actor>             lastVictim{};
		RE::NiPointer<RE::Actor>             lastFollowerKiller{};

		bool                                 npcMode{ false };
		RE::NiPointer<RE::Actor>             winner{};
		std::vector<RE::NiPointer<RE::Actor>> stagePerformers{};
		float                                danceReapplyTimer{ 0.0f };
		int                                  danceReapplyLeft{ 0 };

		std::unordered_set<std::string>      knownKillmoves{};
		std::vector<CapturedAction>          plan{};
		std::vector<float>                   segmentTimes{}; // start time of each replay segment
		std::size_t                          planIndex{ 0 };
		float                                segmentTimer{ 0.0f };
		MusicSectionType                     activeSection{ MusicSectionType::kIntro };

		bool                                 cameraSaved{ false };
		bool                                 cameraOwned{ false };
		bool                                 savedFirstPerson{ false };
		float                                savedWorldFOV{ 0.0f };
		RE::ActorHandle                      savedCameraTarget{};

		bool                                 encoreRequested{ false };
		float                                lastEncoreKeyTime{ -100.0f };
		bool                                 hotkeyDownPrev{ false };
		int                                  encoreCount{ 0 };

		bool                                 previewMode{ false };
		int                                  previewToken{ 0 };

		RE::BSSoundHandle                    musicHandle{};
		RE::TESGlobal*                       danceTokenGlobal{ nullptr };
		RE::TESFaction*                      stagePerformerFaction{ nullptr };
		RE::TESFaction*                      currentFollowerFaction{ nullptr };
		RE::BGSKeyword*                      humanoidKeyword{ nullptr };
		std::string                          currentMusicEdid{};
		int                                  activeDanceToken{ 0 };
		int                                  lastDanceToken{ 0 };

		std::array<RE::TESObjectLIGH*, 3>    stageLightBases{ nullptr, nullptr, nullptr };
		std::vector<RE::ObjectRefHandle>     stageLights{};

		bool                                 bonesSaved{ false };
		std::unordered_map<RE::NiAVObject*, SavedBone> savedBones{};

		AnimEventSink*                       sink{ nullptr };
		DeathEventSink*                      deathSink{ nullptr };

		Showcase() = default;
		Showcase(const Showcase&) = delete;
		Showcase& operator=(const Showcase&) = delete;

		void TickPhase(float a_delta, RE::Actor* a_centerActor);
		void LoadKillmoveTable();
		void ResolveForms();
		[[nodiscard]] bool IsHumanoid(RE::Actor* a_actor) const;
		[[nodiscard]] std::vector<RE::NiPointer<RE::Actor>> CollectFollowers() const;
		void BeginEncounter(RE::Actor* a_actor);
		void TrackDeaths(RE::Actor* a_actor);
		void BuildMontagePlan(float a_introEnd);
		void StartShowcase(RE::Actor* a_winner, bool a_npcMode);
		void StartDance();
		void TriggerCatalogDance(RE::Actor* a_actor, int a_token);
		void ClearCatalogDance(RE::Actor* a_actor);
		void AddStagePerformers(const std::vector<RE::NiPointer<RE::Actor>>& a_actors);
		void ClearStagePerformers();
		void StartFadeOut();
		void Abort();
		void ProtectCamera();
		void ReturnCameraToWinner(RE::Actor* a_center);
		void RestoreCamera();
		void OnSectionChanged(MusicSectionType a_section);

		void TriggerSegment(std::size_t a_index);
		void UpdateMontage(float a_delta);
		void UpdateDance(float a_delta);
		void ApplyProceduralDance(RE::Actor* a_centerActor);
		void RestoreBones();
		void SpawnStageLights(RE::Actor* a_center);
		void ClearStageLights();

		bool PlayMusic(RE::BSSoundHandle& a_handle, const std::string& a_edid);
		void StopMusic(RE::BSSoundHandle& a_handle);
		[[nodiscard]] bool IsKillmoveEvent(const char* a_event) const;
		[[nodiscard]] bool IsNormalAttackEvent(const char* a_event) const;
		[[nodiscard]] float IntroEnd() const;
		[[nodiscard]] float MusicLen() const;
		[[nodiscard]] float BeatBPM() const;
	};
}
