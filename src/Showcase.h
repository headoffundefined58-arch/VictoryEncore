#pragma once

#include "LDACatalog.h"
#include "MusicAnalyzer.h"
#include "OARAnimations.h"
#include "Settings.h"

#include <cstdint>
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
		void PreviewSong(int a_token);
		void StopPreview();
		[[nodiscard]] bool IsPreviewing() const noexcept { return previewMode; }
		[[nodiscard]] int PreviewToken() const noexcept { return previewToken; }
		[[nodiscard]] const std::vector<LDASong>& Songs() const noexcept;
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

		struct CapturedAction
		{
			std::string                 event{};
			RE::NiPointer<RE::Actor>    performer{};
			RE::NiPointer<RE::Actor>    holder{};
			float                       timestamp{ 0.0f };
			bool                        finisher{ false };
		};

		Phase                                phase{ Phase::kIdle };
		float                                clock{ 0.0f };
		float                                phaseTime{ 0.0f };
		float                                montageTime{ 0.0f };
		float                                musicTimer{ 0.0f };
		float                                introEnd{ 0.0f };
		float                                songDuration{ 0.0f };

		bool                                 victoryArmed{ false };
		float                                combatEndTimer{ 0.0f };
		int                                  killCount{ 0 };
		std::vector<RE::NiPointer<RE::Actor>> roster{};
		std::vector<CapturedAction>          captured{};
		RE::NiPointer<RE::Actor>             lastVictim{};
		RE::NiPointer<RE::Actor>             lastFollowerKiller{};
		RE::NiPointer<RE::Actor>             lastAllyCombatant{};

		bool                                 npcMode{ false };
		RE::NiPointer<RE::Actor>             winner{};
		std::vector<RE::NiPointer<RE::Actor>> stagePerformers{};

		std::unordered_set<std::string>      knownKillmoves{};
		std::vector<CapturedAction>          plan{};
		std::vector<float>                   segmentTimes{};
		std::size_t                          planIndex{ 0 };

		bool                                 previewMode{ false };
		int                                  previewToken{ 0 };
		int                                  lastDanceToken{ 0 };
		const LDASong*                       currentSong{ nullptr };
		CameraTrack                          currentCameraTrack{};
		FacialTrack                          currentFacialTrack{};
		std::unordered_map<int, float>       introCache{};

		bool                                 cameraSaved{ false };
		bool                                 cameraOwned{ false };
		bool                                 savedFirstPerson{ false };
		float                                savedWorldFOV{ 0.0f };
		RE::ActorHandle                      savedCameraTarget{};
		RE::NiPoint3                         savedTranslation{};
		RE::NiQuaternion                     savedRotation{};
		RE::NiPointer<RE::Actor>             introFocus{};

		RE::TESGlobal*                       danceTokenGlobal{ nullptr };
		RE::TESFaction*                      stagePerformerFaction{ nullptr };
		RE::TESFaction*                      currentFollowerFaction{ nullptr };
		RE::BGSKeyword*                      humanoidKeyword{ nullptr };
		OAR_API::Animations::IAnimationsInterface* oarAnimations{ nullptr };
		std::uint64_t                        danceEpoch{ 0 };
		float                                danceReapplyTimer{ 0.0f };
		int                                  danceReapplyLeft{ 0 };

		bool                                 spaceWasDown{ false };
		bool                                 volPlusWasDown{ false };
		bool                                 volMinusWasDown{ false };
		float                                volumeHoldTimer{ 0.0f };

		AnimEventSink*                       sink{ nullptr };
		DeathEventSink*                      deathSink{ nullptr };

		Showcase() = default;
		Showcase(const Showcase&) = delete;
		Showcase& operator=(const Showcase&) = delete;

		void TickPhase(float a_delta, RE::Actor* a_centerActor);
		void LoadKillmoveTable();
		void ResolveForms();
		[[nodiscard]] bool IsHumanoid(RE::Actor* a_actor) const;
		[[nodiscard]] static const void* CharacterInstance(RE::Actor* a_actor);
		[[nodiscard]] std::vector<RE::NiPointer<RE::Actor>> CollectFollowers() const;
		void BeginEncounter(RE::Actor* a_actor);
		void TrackDeaths(RE::Actor* a_actor);
		void BuildMontagePlan(float a_introLength);
		float DetectIntroEnd(const LDASong& a_song);
		void StartShowcase(RE::Actor* a_winner, bool a_npcMode);
		void StartDance();
		void AddStagePerformers(const std::vector<RE::NiPointer<RE::Actor>>& a_actors);
		void ClearStagePerformers();
		void StartFadeOut();
		void Abort();
		void HandleHotkeys(float a_delta);
		void ApplyVolumeDelta(int a_step);
		void TriggerLDADance(int a_token);
		void ClearLDADance();
		void IntroCamera(RE::Actor* a_target, float a_montageTime);
		void RestoreCamera();
		void TriggerSegment(std::size_t a_index);
		void UpdateMontage(float a_delta);
		void UpdateDance(float a_delta);

		[[nodiscard]] bool IsKillmoveEvent(const char* a_event) const;
		[[nodiscard]] bool IsNormalAttackEvent(const char* a_event) const;
	};
}
