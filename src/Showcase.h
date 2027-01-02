#pragma once

#include "DancePlayback.h"
#include "GoroshiCatalog.h"
#include "LDACatalog.h"
#include "LDACamera.h"
#include "Settings.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace VE
{
	class DeathEventSink;
	class HitEventSink;
	class StrikeEventSink;

	class Showcase
	{
	public:
		static Showcase& Get();

		// Single-entry point for a confirmed kill, fed by both TESDeathEvent
		// and the corpse-scan fallback. Deduplicates by victim FormID so a
		// kill is attributed once even when both paths see it.
		void NotifyDeathFallback(RE::Actor* a_dying, RE::Actor* a_killer);
		void NotifyFollowerKill(RE::Actor* a_follower);
		void NotifyPartyKill(RE::Actor* a_killer);
		// Damage attribution for the center-rights decision (TESHitEvent).
		void AddHitDamage(RE::Actor* a_cause, RE::Actor* a_target, float a_damage);
		// Animation-graph timestamps for attack / killmove starts: used only
		// to cut the screen-replay clip to the winning side's lethal blow.
		void RecordStrikeEvent(const char* a_event, RE::Actor* a_actor);
		// Mid-dance pull: configured dance partners that were not on stage at
		// showcase start are pulled into the formation ring while dancing.
		void PullDancePartners();
		[[nodiscard]] std::vector<std::string> GetFollowerNames() const;
		void Initialize();
		void Reset();
		void OnSettingsChanged();
		void StartNPCShowcase(RE::Actor* a_killer);
		// Player-defeat interception (ParticipantGuard): returns true when
		// the fatal NPC blow is swallowed and the NPC victory showcase takes
		// over; the player survives.
		bool NotifyPlayerDefeated(RE::Actor* a_player, RE::Actor* a_attacker);
		void PreviewSong(int a_token);
		void StopPreview();
		// Menu clicks run inside the input-dispatch chain; toggling the
		// control map there crashes other input sinks (e.g. TK Dodge reads a
		// half-toggled ControlMap with an invalid key index). Queue the
		// request instead and execute it on the next Actor::Update frame.
		void RequestPreview(int a_token) { pendingPreviewRequest.store(a_token, std::memory_order_release); }
		void RequestStopPreview() { pendingPreviewRequest.store(-1, std::memory_order_release); }
		[[nodiscard]] bool IsPreviewing() const noexcept { return previewMode; }
		[[nodiscard]] int PreviewToken() const noexcept { return previewToken; }
		[[nodiscard]] const std::vector<LDASong>& Songs() const noexcept;
		[[nodiscard]] std::string ByTokenTitle(int a_token) const;
		void OnFrame(float a_delta);

	private:
		enum class Phase
		{
			kIdle,
			kIntro,   // intro window [0, introEnd): dance + kill replays, stage dark
			kDance,   // main song [introEnd, songDuration): dance, stage lit
			kFadeOut,
		};

		enum class DanceMode
		{
			kNone,
			kLdaR,
			kGoroshi,
		};

		// Pre-show state of one performer. Everything is restored when the
		// performance ends: the original cell/position/rotation, collision,
		// AI, character-controller flags, the interrupted scene and the
		// combat target the dancer was fighting.
		struct StageBackup
		{
			RE::NiPointer<RE::Actor> actor{};
			RE::NiPoint3             position{};
			RE::NiPoint3             angle{};
			RE::TESObjectCELL*       cell{ nullptr };
			RE::TESWorldSpace*       world{ nullptr };
			RE::BGSScene*            scene{ nullptr };
			RE::ActorHandle          combatTarget{};
			bool                     collision{ true };
			bool                     aiEnabled{ true };
			bool                     hasCharController{ false };
			bool                     ccNoSim{ false };
			bool                     ccNoCharacterCollisions{ false };
			bool                     ccNotPushable{ false };
			float                    ccGravity{ 0.0f };
		};

		// One companion's staggered approach to its ring spot around C
		// (fallback path only, when the MMD stage cell is unavailable).
		struct ApproachState
		{
			RE::NiPointer<RE::Actor> actor{};
			RE::NiPoint3             startPos{};
			RE::NiPoint3             targetPos{};
			float                    startYaw{ 0.0f };
			float                    targetYaw{ 0.0f };
			float                    delay{ 0.0f };
			float                    elapsed{ 0.0f };
			float                    duration{ 0.75f };
			bool                     done{ false };
		};

		// A dancer pinned to its stage-local mark for a short settle window
		// after the teleport (cell streaming / follower catch-up can displace
		// actors for a frame or two).
		struct StageAnchor
		{
			RE::NiPointer<RE::Actor> actor{};
			RE::NiPoint3             pos{};
			float                    yaw{ 0.0f };
		};

		Phase                                phase{ Phase::kIdle };
		float                                clock{ 0.0f };
		float                                lastHeartbeat{ 0.0f };
		float                                phaseTime{ 0.0f };
		float                                musicTimer{ 0.0f };
		float                                lastMusicPos{ 0.0f };
		float                                introEnd{ 0.0f };
		float                                songDuration{ 0.0f };
		// Music time of the choreography's beat 0. 0 for dance-package music
		// (its clip is authored for the whole track, intro included); for
		// custom music it is the beat-aligned post-intro cut-in so the dance
		// enters on the first body beat and the intro is never mistaken for
		// the dance start beat.
		float                                danceStartOffset{ 0.0f };
		float                                beatPeriod{ 0.0f };
		float                                beatPhase{ 0.0f };
		bool                                 beatGridValid{ false };

		bool                                 victoryArmed{ false };
		float                                combatEndTimer{ 0.0f };
		float                                lastPartyKillTime{ -100.0f };
		float                                lastVictoryBlockLog{ -100.0f };
		int                                  killCount{ 0 };
		// Victory qualification: the largest hostile roster seen this
		// encounter (routine 1-3 enemy fights do not start the encore) and
		// whether a "powerful" unit (level >= player+gap) was defeated.
		int                                  rosterPeak{ 0 };
		bool                                 killedStrongEnemy{ false };
		std::vector<RE::NiPointer<RE::Actor>> roster{};
		std::unordered_set<RE::FormID>       processedDeaths{};
		RE::NiPointer<RE::Actor>             lastFollowerKiller{};
		RE::NiPointer<RE::Actor>             lastPartyKiller{};
		RE::NiPointer<RE::Actor>             lastAllyCombatant{};
		bool                                 playerEngaged{ false };
		std::unordered_set<RE::Actor*>       engagedFollowers{};
		std::unordered_set<RE::Actor*>       engagedAllies{};
		// Center-rights (C位) combat stats, reset per encounter and read once
		// at showcase start: a follower with strictly more kills or strictly
		// more damage than the player takes the C position (ties keep the
		// player). The decision is made once and never re-evaluated mid-show.
		int                                  playerKills{ 0 };
		float                                playerDamage{ 0.0f };
		std::unordered_map<RE::FormID, int>  followerKills{};
		std::unordered_map<RE::FormID, float> followerDamage{};
		float                                partnerPullTimer{ 0.0f };
		float                                unequipCheckTimer{ 0.0f };
		float                                targetRefreshTimer{ 0.0f };

		bool                                 npcMode{ false };
		RE::NiPointer<RE::Actor>             winner{};
		std::vector<RE::NiPointer<RE::Actor>> stagePerformers{};
		std::vector<StageBackup>             stageBackup{};
		std::vector<ApproachState>           approachQueue{};
		// Fixed C-position point of the current formation; companions stand
		// on the ring around it.
		RE::NiPoint3                         cCenter{};
		float                                cYaw{ 0.0f };

		// MMD Stage (mmdsteage.esp, cell "0mmdstage"): every preview and every
		// victory encore is staged there. Dancers are teleported to the
		// platform, stage lights/decor are switched off during the intro
		// (darkness) and switched on when the main song starts.
		RE::TESObjectCELL*                   stageCell{ nullptr };
		bool                                 stageResolved{ false };
		int                                  stageLightingState{ -1 }; // -1 unknown, 0 dark, 1 lit
		int                                  stageLightPasses{ 0 };
		float                                stageLightTimer{ 0.0f };
		float                                stageAnchorTimer{ 0.0f };
		std::vector<StageAnchor>             stageAnchors{};

		bool                                 previewMode{ false };
		int                                  previewToken{ 0 };
		std::atomic<int>                     pendingPreviewRequest{ 0 };
		int                                  lastDanceToken{ 0 };
		DanceMode                            danceMode{ DanceMode::kNone };
		std::vector<LDASong>                 songView{};
		const LDASong*                       currentSong{ nullptr };
		const GoroshiSong*                   currentGoroshi{ nullptr };
		FacialTrack                          currentFacialTrack{};
		CameraTrack                          currentCameraTrack{};
		std::uint64_t                        danceEpoch{ 0 };
		std::vector<DanceClockTarget>        danceClockTargets{};

		RE::BGSKeyword*                      humanoidKeyword{ nullptr };

		bool                                 controlsLocked{ false };
		bool                                 spaceWasDown{ false };

		// Recent attack / killmove starts (QPC time) used to delimit the
		// lethal blow that becomes the intro screen replay.
		struct StrikeMark
		{
			RE::FormID  actor{ 0 };
			double      time{ 0.0 };
			bool        killmove{ false };
			std::string event{};
		};
		std::vector<StrikeMark>               strikeMarks{};
		std::unordered_set<RE::FormID>        strikeSinkForms{};
		std::unordered_set<std::string>       knownKillmoves{};

		DeathEventSink*                      deathSink{ nullptr };
		HitEventSink*                        hitSink{ nullptr };

		Showcase() = default;
		Showcase(const Showcase&) = delete;
		Showcase& operator=(const Showcase&) = delete;

		void TickPhase(float a_delta, RE::Actor* a_centerActor);
		void UpdateFormationApproach(float a_delta);
		void UpdateStageAnchors(float a_delta);
		void ResolveForms();
		[[nodiscard]] const void* CharacterInstance(RE::Actor* a_actor) const;
		void RefreshDanceTargets();
		[[nodiscard]] bool IsHumanoid(RE::Actor* a_actor) const;
		// Level-gap rule: enemy level >= player level + strongEnemyLevelGap.
		[[nodiscard]] bool IsPowerfulEnemy(const RE::Actor* a_enemy, const RE::Actor* a_player) const;
		[[nodiscard]] bool HasActiveHostile(RE::Actor* a_center, float a_radius) const;
		[[nodiscard]] std::vector<RE::NiPointer<RE::Actor>> CollectFollowers() const;
		void BeginEncounter(RE::Actor* a_actor);
		void TrackDeaths(RE::Actor* a_actor);
		void LoadStrikeTables();
		void EnsureStrikeSink(RE::Actor* a_actor);
		void MarkFatalBlowFor(RE::Actor* a_killer, double a_now);
		[[nodiscard]] float DanceTime() const noexcept;
		void StartShowcase(RE::Actor* a_winner, bool a_npcMode);
		void StartShowcaseGroup(const std::vector<RE::Actor*>& a_winners, bool a_npcMode);
		void AddStagePerformers(const std::vector<RE::NiPointer<RE::Actor>>& a_actors,
			RE::Actor* a_center = nullptr);
		void ClearStagePerformers();
		void CaptureStageBackup();
		void CaptureBackupFor(const RE::NiPointer<RE::Actor>& a_handle);
		void ApplyStageOptions();
		void EnforceUnequip();
		void StartFadeOut();
		void Abort();
		void HandleSceneHotkeys(float a_delta);
		void BeginDanceStage();
		void ClearDance();
		void LockControls();
		void UnlockControls();
		void TriggerGoroshiDance();
		void BuildSongView();
		[[nodiscard]] DanceMode ActiveSongMode() const noexcept;
		[[nodiscard]] float MusicPosition() const noexcept;
		[[nodiscard]] bool MusicPlaying() const noexcept;
		void StopMusic();
		void RestoreCamera();
		void UpdateIntro(float a_delta);
		void EndIntro();
		void UpdateDance(float a_delta);
		[[nodiscard]] float FinalizeIntro(float a_detected, float a_duration) const;

		// --- MMD stage helpers ---
		void ResolveStageCell();
		[[nodiscard]] bool RingSlot(std::size_t a_order, RE::NiPoint3& a_pos, float& a_yaw) const;
		void TeleportToStage(RE::Actor* a_actor, const RE::NiPoint3& a_pos, float a_yaw);
		int ApplyStageLighting(bool a_lit);
		void EnsureStageLighting(bool a_lit);
	};
}
