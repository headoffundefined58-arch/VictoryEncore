#pragma once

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

		void RecordKillmove(const char* a_event, RE::Actor* a_performer);
		[[nodiscard]] bool ShouldCaptureFrom(RE::Actor* a_actor) const;
		void Initialize();
		void Reset();
		void OnSettingsChanged();
		void StartKillerShowcase(RE::Actor* a_killer);
		void OnFrame(float a_delta);
		void OnCameraUpdate(float a_delta);

	private:
		void TickPhase(float a_delta, RE::Actor* a_centerActor);
		enum class Phase
		{
			kIdle,
			kMontage,
			kBlackout,
			kDance,
			kFadeOut,
		};

		struct SavedBone
		{
			RE::NiPoint3  translate;
			RE::NiMatrix3 rotate;
		};

		struct CapturedKillmove
		{
			std::string                 event{};
			RE::NiPointer<RE::Actor>    performer{};
		};

		Phase                              phase{ Phase::kIdle };
		float                              clock{ 0.0f };
		float                              phaseTime{ 0.0f };
		float                              montageTime{ 0.0f };
		float                              musicTimer{ 0.0f };
		float                              segmentDuration{ 2.2f };

		bool                               wasInCombat{ false };
		bool                               victoryArmed{ false };
		float                              combatEndTimer{ 0.0f };
		int                                killCount{ 0 };
		std::vector<RE::NiPointer<RE::Actor>> roster{};
		std::vector<CapturedKillmove>      captured{};
		RE::NiPointer<RE::Actor>           lastVictim{};

		bool                               killerMode{ false };
		RE::NiPointer<RE::Actor>           killerActor{};

		std::unordered_set<std::string>    knownKillmoves{};
		std::vector<CapturedKillmove>      plan{};
		std::size_t                        planIndex{ 0 };
		float                              segmentTimer{ 0.0f };

		bool                               encoreRequested{ false };
		float                              lastEncoreKeyTime{ -100.0f };
		bool                               hotkeyDownPrev{ false };
		int                                encoreCount{ 0 };

		RE::BSSoundHandle                  musicHandle{};
		RE::TESGlobal*                     danceTokenGlobal{ nullptr };
		RE::TESFaction*                    stagePerformerFaction{ nullptr };
		RE::BGSKeyword*                    humanoidKeyword{ nullptr };
		std::string                        currentMusicEdid{};
		int                                activeDanceToken{ 0 };
		int                                lastDanceToken{ 0 };
		std::vector<RE::NiPointer<RE::Actor>> stagePerformers{};

		RE::TESImageSpaceModifier*         imodBlackout{ nullptr };
		RE::TESImageSpaceModifier*         imodFadeUp{ nullptr };
		RE::TESImageSpaceModifier*         imodStageDim{ nullptr };
		RE::TESImageSpaceModifier*         imodKillCut{ nullptr };
		std::array<RE::TESObjectLIGH*, 3>  stageLightBases{ nullptr, nullptr, nullptr };
		std::vector<RE::ObjectRefHandle>   stageLights{};

		bool                               cameraSaved{ false };
		bool                               savedFirstPerson{ false };
		float                              savedWorldFOV{ 80.0f };
		RE::ActorHandle                    savedCameraTarget{};
		bool                               bonesSaved{ false };
		std::unordered_map<RE::NiAVObject*, SavedBone> savedBones{};

		AnimEventSink*                     sink{ nullptr };
		DeathEventSink*                    deathSink{ nullptr };

		Showcase() = default;
		Showcase(const Showcase&) = delete;
		Showcase& operator=(const Showcase&) = delete;

		void LoadKillmoveTable();
		void ResolveForms();
		[[nodiscard]] bool IsHumanoid(RE::Actor* a_actor) const;
		[[nodiscard]] std::vector<RE::NiPointer<RE::Actor>> CollectFollowers(RE::PlayerCharacter* a_player) const;
		void BeginEncounter(RE::PlayerCharacter* a_player);
		void TrackDeaths(RE::PlayerCharacter* a_player);
		void BuildMontagePlan(float a_introEnd);
		void StartShowcase(RE::PlayerCharacter* a_player);
		void StartBlackout();
		void StartDance(RE::Actor* a_centerActor);
		void TriggerCatalogDance(RE::Actor* a_actor, int a_token);
		void ClearCatalogDance(RE::Actor* a_actor);
		void AddStagePerformers(const std::vector<RE::NiPointer<RE::Actor>>& a_actors);
		void ClearStagePerformers();
		void StartFadeOut();
		void Abort();

		void TriggerSegment(std::size_t a_index, RE::PlayerCharacter* a_player);
		void UpdateMontage(float a_delta, RE::PlayerCharacter* a_player);
		void UpdateDance(float a_delta, RE::Actor* a_centerActor);
		void ApplyProceduralDance(RE::Actor* a_centerActor);
		void RestoreBones();
		void SpawnStageLights(RE::Actor* a_center);
		void ClearStageLights();

		bool PlayMusic(RE::BSSoundHandle& a_handle, const std::string& a_edid);
		void StopMusic(RE::BSSoundHandle& a_handle);
		void SaveCamera();
		void RestoreCamera();
		void ApplyCamera(float a_delta);

		[[nodiscard]] bool IsKillmoveEvent(const char* a_event) const;
		[[nodiscard]] float IntroEnd() const;
		[[nodiscard]] float MusicLen() const;
		[[nodiscard]] float BeatBPM() const;
	};
}
