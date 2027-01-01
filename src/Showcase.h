#pragma once

#include "GoroshiCatalog.h"
#include "LDACatalog.h"
#include "LDACamera.h"
#include "Settings.h"

#include <array>
#include <atomic>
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
		void NotifyPartyKill(RE::Actor* a_killer);
		[[nodiscard]] bool ShouldCaptureFrom(RE::Actor* a_actor) const;
		[[nodiscard]] std::vector<std::string> GetFollowerNames() const;
		void Initialize();
		void Reset();
		void OnSettingsChanged();
		void StartNPCShowcase(RE::Actor* a_killer);
		void PreviewSong(int a_token);
		void StopPreview();
		// Menu clicks run inside the input-dispatch chain; toggling the
		// control map there crashes other input sinks (e.g. TK Dodge reads a
		// half-toggled ControlMap with an invalid key index). Queue the
		// request instead and execute it on the next Actor::Update frame.
		void RequestPreview(int a_token) { pendingPreviewRequest.store(a_token, std::memory_order_release); }
		void RequestStopPreview() { pendingPreviewRequest.store(-1, std::memory_order_release); }
		// Same deferral for the other menu actions that touch the control
		// map, actor positions, or AI state.
		void RequestDismiss() { pendingDismiss.store(true, std::memory_order_release); }
		void RequestLoadFormation(int a_slot) { pendingFormationSlot.store(a_slot, std::memory_order_release); }
		// LDA-R actor management: place dancer slot a_index in front of the
		// player, executed on the next main-thread frame.
		void RequestPlaceDancer(int a_index) { pendingPlaceDancer.store(a_index, std::memory_order_release); }
		[[nodiscard]] bool IsPreviewing() const noexcept { return previewMode; }
		[[nodiscard]] int PreviewToken() const noexcept { return previewToken; }
		[[nodiscard]] const std::vector<LDASong>& Songs() const noexcept;
		[[nodiscard]] std::string ByTokenTitle(int a_token) const;
		void OnFrame(float a_delta);

		// Troupe / formation controls.
		void DismissDancers();
		[[nodiscard]] int MaxDancers() const noexcept;
		[[nodiscard]] int ActiveDancerCount() const noexcept { return static_cast<int>(stagePerformers.size()); }
		[[nodiscard]] int SavedFormationCount() const noexcept { return static_cast<int>(Settings::kFormationSlots); }
		void SetMaxDancers(int a_count);
		void SaveFormation(int a_slot);
		void LoadFormation(int a_slot);
		[[nodiscard]] DancerOffset FormationAt(int a_index) const noexcept;
		void SetFormationAt(int a_index, const DancerOffset& a_offset);
		[[nodiscard]] std::string DancerName(int a_index) const;

		// LDA-R performer-slot model (PerformanceActors.h / ActorManager.h).
		// MaxPerformers = 5. Any character (the player included) can occupy a
		// slot; a slot's placement is an absolute cell/world + position +
		// angle captured from the player's feet, and one slot is the camera
		// anchor (CameraAnchorSelection).
		static constexpr int kActorSlots = 5;
		struct SlotCandidate
		{
			RE::ActorHandle handle{};
			std::string     name{};
			bool            isPlayer{ false };
		};
		enum class ActorAction : int
		{
			None = 0,
			Place,
			Remove,
			Camera,
			Player,
		};
		struct ActorPlacement
		{
			RE::FormID   cell{ 0 };
			RE::FormID   world{ 0 };
			RE::NiPoint3 position{};
			RE::NiPoint3 angle{};
			bool         valid{ false };
		};
		struct ActorSnapshot
		{
			std::array<std::string, kActorSlots> names{};
			std::array<bool, kActorSlots>        assigned{};
			std::array<bool, kActorSlots>        placed{};
			int                                  cameraAnchor{ 0 };
			bool                                 hasPlayer{ false };
			int                                  count{ 0 };
		};
		void AssignSlot(int a_index, RE::Actor* a_actor);
		void ClearSlot(int a_index);
		[[nodiscard]] RE::Actor* SlotActor(int a_index) const;
		[[nodiscard]] std::vector<SlotCandidate> SlotCandidates() const;
		[[nodiscard]] ActorSnapshot ActorManagementSnapshot() const;
		[[nodiscard]] int CameraAnchorSlot() const noexcept { return cameraAnchorSlot; }
		// Menu clicks run inside the input-dispatch chain; actor placement and
		// cancellation touch game objects, so queue them for OnFrame.
		void RequestActorAction(ActorAction a_action, int a_slot)
		{
			pendingActorAction.store(
				static_cast<int>(a_action) * 16 + (std::clamp)(a_slot, 0, kActorSlots - 1),
				std::memory_order_release);
		}

	private:
		enum class Phase
		{
			kIdle,
			kMontage,
			kDance,
			kFadeOut,
		};

		// Which installed dance mod drives the showcase. Detected once at init:
		// LDA (Dance Studio / LDA-R assets) when DanceStudioData forms resolve,
		// otherwise the classic Lets Dance Again FNIS route.
		enum class DanceMode
		{
			kNone,
			kLdaR,
			kGoroshi,
		};

		struct CapturedAction
		{
			std::string                 event{};
			RE::NiPointer<RE::Actor>    performer{};
			RE::NiPointer<RE::Actor>    holder{};
			float                       timestamp{ 0.0f };
			bool                        finisher{ false };
		};

		struct StageBackup
		{
			RE::NiPointer<RE::Actor> actor{};
			RE::NiPoint3             position{};
			bool                     collision{ true };
			bool                     aiEnabled{ true };
		};

		Phase                                phase{ Phase::kIdle };
		float                                clock{ 0.0f };
		float                                lastHeartbeat{ 0.0f };
		float                                phaseTime{ 0.0f };
		float                                montageTime{ 0.0f };
		float                                musicTimer{ 0.0f };
		float                                introEnd{ 0.0f };
		float                                songDuration{ 0.0f };

		bool                                 victoryArmed{ false };
		float                                combatEndTimer{ 0.0f };
		float                                lastPartyKillTime{ -100.0f };
		int                                  killCount{ 0 };
		std::vector<RE::NiPointer<RE::Actor>> roster{};
		std::vector<CapturedAction>          captured{};
		RE::NiPointer<RE::Actor>             lastVictim{};
		RE::NiPointer<RE::Actor>             lastFollowerKiller{};
		RE::NiPointer<RE::Actor>             lastPartyKiller{};
		RE::NiPointer<RE::Actor>             lastAllyCombatant{};
		// Everyone who fought on the party side during the armed encounter;
		// all of them are winners when the encounter clears.
		bool                                 playerEngaged{ false };
		std::unordered_set<RE::Actor*>       engagedFollowers{};
		std::unordered_set<RE::Actor*>       engagedAllies{};

		bool                                 npcMode{ false };
		RE::NiPointer<RE::Actor>             winner{};
		std::vector<RE::NiPointer<RE::Actor>> stagePerformers{};
		std::vector<StageBackup>             stageBackup{};
		// LDA-R slots: persistent manual assignments of any character
		// (player included) to performer slot i. Survive showcases; a valid
		// slot occupant is preferred when the next show casts its dancers.
		std::array<RE::ActorHandle, kActorSlots> slotActors{};
		// LDA-R Capture(player): cell/world + absolute position + angle of
		// the spot the player stood on when the slot was placed. Slot 0
		// doubles as the stage anchor; later showcases restore these exact
		// coordinates (Move / SetPosition + SetAngle).
		std::array<ActorPlacement, kActorSlots> slotPlacements{};
		int cameraAnchorSlot{ 0 };

		std::unordered_set<std::string>      knownKillmoves{};
		std::vector<CapturedAction>          plan{};
		std::vector<float>                   segmentTimes{};
		std::size_t                          planIndex{ 0 };

		bool                                 previewMode{ false };
		int                                  previewToken{ 0 };
		std::atomic<int>                     pendingPreviewRequest{ 0 };
		std::atomic<bool>                    pendingDismiss{ false };
		std::atomic<int>                     pendingFormationSlot{ -1 };
		std::atomic<int>                     pendingPlaceDancer{ -1 };
		std::atomic<int>                     pendingActorAction{ 0 };
		int                                  lastDanceToken{ 0 };
		DanceMode                            danceMode{ DanceMode::kNone };
		std::vector<LDASong>                 songView{};
		const LDASong*                       currentSong{ nullptr };
		const GoroshiSong*                   currentGoroshi{ nullptr };
		CameraTrack                          currentCameraTrack{};
		CameraTrack                          emptyCameraTrack{};
		FacialTrack                          currentFacialTrack{};
		std::uint64_t                        danceEpoch{ 0 };

		bool                                 cameraSaved{ false };
		bool                                 cameraOwned{ false };
		bool                                 savedFirstPerson{ false };
		float                                savedWorldFOV{ 0.0f };
		RE::ActorHandle                      savedCameraTarget{};
		RE::NiPoint3                         savedTranslation{};
		RE::NiQuaternion                     savedRotation{};
		RE::NiPointer<RE::Actor>             introFocus{};

		RE::BGSKeyword*                      humanoidKeyword{ nullptr };

		bool                                 controlsLocked{ false };

		// Interactive scene keys (active only while a show/preview runs):
		// Space ends the scene, numpad +/- sets volume, camera keys are read
		// by LDACameraController::UpdateManual.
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
		[[nodiscard]] const void* CharacterInstance(RE::Actor* a_actor) const;
		[[nodiscard]] bool IsHumanoid(RE::Actor* a_actor) const;
		[[nodiscard]] bool HasActiveHostile(RE::Actor* a_center, float a_radius) const;
		[[nodiscard]] std::vector<RE::NiPointer<RE::Actor>> CollectFollowers() const;
		void BeginEncounter(RE::Actor* a_actor);
		void TrackDeaths(RE::Actor* a_actor);
		void BuildMontagePlan(float a_introLength);
		void StartShowcase(RE::Actor* a_winner, bool a_npcMode);
		void StartShowcaseGroup(const std::vector<RE::Actor*>& a_winners, bool a_npcMode);
		void AddStagePerformers(const std::vector<RE::NiPointer<RE::Actor>>& a_actors);
		void ClearStagePerformers();
		void ApplyStageOptions();
		void StartFadeOut();
		void Abort();
		RE::Actor* DanceCameraTarget();
		void FixCameraAnchor();
		void PlaceDancer(int a_index);
		void HandleSceneHotkeys(float a_delta);
		void ApplyVolumeDelta(int a_step);
		void BeginDanceStage();
		void ClearDance();
		void LockControls();
		void UnlockControls();
		void TriggerGoroshiDance();
		void BuildSongView();
		[[nodiscard]] float MusicPosition() const noexcept;
		[[nodiscard]] bool MusicPlaying() const noexcept;
		void StopMusic();
		void IntroCamera(RE::Actor* a_target, float a_montageTime);
		void RestoreCamera();
		void TriggerSegment(std::size_t a_index);
		void UpdateMontage(float a_delta);
		void UpdateDance(float a_delta);

		[[nodiscard]] bool IsKillmoveEvent(const char* a_event) const;
		[[nodiscard]] bool IsNormalAttackEvent(const char* a_event) const;
	};
}
