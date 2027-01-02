#include "PCH.h"

#include "Showcase.h"
#include "DancePlayback.h"
#include "GoroshiAudio.h"
#include "LDAAudio.h"
#include "LDAAnimationClock.h"
#include "LDAFacial.h"
#include "HUDGate.h"
#include "I18n.h"
#include "MainPump.h"
#include "ParticipantGuard.h"
#include "Platform.h"
#include "ReplayPlanner.h"
#include "SessionInputGate.h"
#include "SMFMenu.h"
#include "MusicCatalog.h"
#include "MusicAnalyzer.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <string_view>

namespace
{
	using namespace VE;

	constexpr const char* kKillmoveTable = "Data\\SKSE\\Plugins\\VictoryEncore\\killmoves.txt";
	constexpr const char* kKillmoveTableAlt = "..\\Data\\SKSE\\Plugins\\VictoryEncore\\killmoves.txt";
	constexpr const char* kDanceResetEvent = "IdleForceDefaultState";
	constexpr std::size_t kMaxCaptured = 64;

	std::string Lower(std::string a_value)
	{
		std::transform(a_value.begin(), a_value.end(), a_value.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return a_value;
	}

	bool StartsWith(const std::string& a_value, const char* a_prefix)
	{
		const std::string p(a_prefix);
		return a_value.size() >= p.size() && a_value.compare(0, p.size(), p) == 0;
	}

	bool UnequipSlot(RE::Actor* a_actor, RE::TESBoundObject* a_object,
		RE::ExtraDataList* a_extraData = nullptr)
	{
		if (!a_actor || !a_object) return false;
		auto* mgr = RE::ActorEquipManager::GetSingleton();
		if (!mgr) return false;
		// Force + apply now: a queued unequip inside the dance idle can
		// otherwise leave the weapon visually attached.
		if (mgr->UnequipObject(a_actor, a_object, a_extraData, 1, nullptr,
				false, true, false, true)) {
			return true;
		}
		// Retry on the queued path with the item's extra data: enchanted /
		// tempered items and busy graphs reject the immediate path.
		return mgr->UnequipObject(a_actor, a_object, a_extraData, 1, nullptr,
			true, true, false, true);
	}

	RE::ExtraDataList* FirstExtra(const RE::InventoryEntryData* a_entry)
	{
		return a_entry && a_entry->extraLists && !a_entry->extraLists->empty()
			? a_entry->extraLists->front() : nullptr;
	}

	// --- MMD Stage (mmdsteage.esp) ---------------------------------------
	constexpr const char* kStageCellEditorID = "0mmdstage";
	constexpr float       kStageFloorZ = 0.0f;
	constexpr float       kStageAnchorSeconds = 2.0f;
	constexpr float       kRingInnerRadius = 150.0f;
	constexpr float       kRingStep = 95.0f;
	constexpr int         kRingCapacity = 6;

	bool IsStageTriggerBase(RE::TESBoundObject* a_base)
	{
		const char* id = a_base ? a_base->GetFormEditorID() : nullptr;
		return id && std::string_view(id) == "stagemmdtrigger";
	}

	// CommonLibSSE-NG v3.6.0 (the pinned version) does not expose
	// TESObjectREFR::Enable; call the engine function through the same
	// relocated id upstream uses. MoveTo_Impl is private in v3.6.0, so the
	// cell teleport goes through the public Offset table entry.
	void EnableRef(RE::TESObjectREFR* a_ref)
	{
		if (!a_ref) return;
		using func_t = void(RE::TESObjectREFR*, bool);
		constexpr auto kEnableRef = RELOCATION_ID(19373, 19800);
		static REL::Relocation<func_t> func{ kEnableRef };
		func(a_ref, false);
	}

	void MoveRefTo(RE::TESObjectREFR* a_ref, RE::TESObjectCELL* a_cell,
		RE::TESWorldSpace* a_world, const RE::NiPoint3& a_pos, const RE::NiPoint3& a_rot)
	{
		if (!a_ref) return;
		using func_t = void(RE::TESObjectREFR*, const RE::ObjectRefHandle&, RE::TESObjectCELL*,
			RE::TESWorldSpace*, const RE::NiPoint3&, const RE::NiPoint3&);
		static REL::Relocation<func_t> func{ RE::Offset::TESObjectREFR::MoveTo };
		const auto handle = a_ref->CreateRefHandle();
		func(a_ref, handle, a_cell, a_world, a_pos, a_rot);
	}

	// Stage-owned props, lights and audience that make up the "lit" stage:
	// all vanilla LIGH refs (the stage's real light sources), the mod's
	// emissive light / audience meshes and fireworks, plus the vanilla
	// ambient FX (dust beams, smoke) placed in the cell. The platform itself
	// (mmd_sta_main) and the architecture are never touched.
	bool IsStageDecorBase(RE::TESBoundObject* a_base)
	{
		if (!a_base) return false;
		if (a_base->GetFormType() == RE::FormType::Light) return true;
		const char* id = a_base->GetFormEditorID();
		if (!id || !*id) return false;
		const std::string_view s(id);
		if (s.rfind("mmd_l", 0) == 0 || s.rfind("mmd_light", 0) == 0 ||
			s.rfind("mmd_firework", 0) == 0) {
			return true;
		}
		return s == "yanhua" || s == "FXAmbBeamDust04" || s == "FXSmokeWispsLg2x1Adjust" ||
			s.rfind("FXLight", 0) == 0;
	}
}

namespace VE
{
	class AnimEventSink final : public RE::BSTEventSink<RE::BSAnimationGraphEvent>
	{
	public:
		explicit AnimEventSink(RE::Actor* a_owner) : ownerFormID(a_owner ? a_owner->GetFormID() : 0) {}

		RE::BSEventNotifyControl ProcessEvent(const RE::BSAnimationGraphEvent* a_event,
			RE::BSTEventSource<RE::BSAnimationGraphEvent>*) override
		{
			if (!a_event) return RE::BSEventNotifyControl::kContinue;
			RE::Actor* actor = nullptr;
			if (a_event->holder) {
				if (auto* ref = const_cast<RE::TESObjectREFR*>(a_event->holder)) {
					actor = ref->As<RE::Actor>();
				}
			}
			// BSAnimationGraphEvent::holder is frequently null on graph
			// events; fall back to the actor this sink was attached to.
			if (!actor) actor = RE::TESForm::LookupByID<RE::Actor>(ownerFormID);
			if (actor) Showcase::Get().RecordAction(a_event->tag.c_str(), actor);
			return RE::BSEventNotifyControl::kContinue;
		}

	private:
		RE::FormID ownerFormID{ 0 };
	};

	class DeathEventSink final : public RE::BSTEventSink<RE::TESDeathEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::TESDeathEvent* a_event,
			RE::BSTEventSource<RE::TESDeathEvent>*) override
		{
			if (!a_event) return RE::BSEventNotifyControl::kContinue;
			auto* dying = a_event->actorDying.get() ? a_event->actorDying.get()->As<RE::Actor>() : nullptr;
			auto* killer = a_event->actorKiller.get() ? a_event->actorKiller.get()->As<RE::Actor>() : nullptr;
			// Do not gate on `dead` or actorKiller: Skyrim fires TESDeathEvent
			// during the dying transition with `dead` unset and actorKiller
			// frequently null, which previously dropped every kill and left
			// the intro with no replay (segments=0). GetKiller() is the
			// reliable fallback once the kill has been committed.
			if (!killer && dying) killer = dying->GetKiller();
			auto* player = RE::PlayerCharacter::GetSingleton();
			Showcase& sc = Showcase::Get();
			if (dying) {
				spdlog::info("[VictoryEncore] death event: dying='{}' killer='{}' dead={} inCombat={}",
					dying->GetName(), killer ? killer->GetName() : "(none)",
					a_event->dead, dying->IsInCombat());
			}
			if (dying && killer && killer != dying) {
				if (dying == player && killer != player && Settings::Get().npcVictory) {
					// NPC winner: record the killer's kill animation first so
					// the intro replays it, then start the NPC showcase.
					sc.NotifyDeathFallback(player, killer);
					sc.StartNPCShowcase(killer);
				} else {
					sc.NotifyDeathFallback(dying, killer);
					if (killer != player && killer->IsPlayerTeammate() &&
						Settings::Get().followerVictory) {
						sc.NotifyFollowerKill(killer);
					}
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	// Damage attribution for the center-rights decision. TESHitEvent does
	// not carry the damage amount, so each hit is estimated from the weapon's
	// attack damage (spells/other sources use a flat estimate). Only hits
	// landing on non-party actors while the encounter is running count.
	class HitEventSink final : public RE::BSTEventSink<RE::TESHitEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event,
			RE::BSTEventSource<RE::TESHitEvent>*) override
		{
			if (!a_event || !a_event->target || !a_event->cause) {
				return RE::BSEventNotifyControl::kContinue;
			}
			auto* target = a_event->target.get()->As<RE::Actor>();
			auto* cause = a_event->cause.get()->As<RE::Actor>();
			if (!target || !cause || target == cause) {
				return RE::BSEventNotifyControl::kContinue;
			}
			float damage = 6.0f;
			if (a_event->source) {
				if (auto* weap = RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_event->source)) {
					damage = static_cast<float>(weap->GetAttackDamage());
				} else {
					damage = 10.0f;
				}
			}
			Showcase::Get().AddHitDamage(cause, target, damage);
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	Showcase& Showcase::Get()
	{
		static Showcase instance;
		return instance;
	}

	const std::vector<LDASong>& Showcase::Songs() const noexcept
	{
		return songView;
	}

	std::string Showcase::ByTokenTitle(int a_token) const
	{
		if (const auto* song = LDACatalog::Get().ByToken(a_token)) return song->title;
		if (const auto* song = GoroshiCatalog::Get().ByToken(a_token)) return song->title;
		return {};
	}

	void Showcase::LoadKillmoveTable()
	{
		knownKillmoves.clear();
		std::ifstream f(kKillmoveTable);
		if (!f.is_open()) f.open(kKillmoveTableAlt);
		std::string line;
		while (std::getline(f, line)) {
			if (!line.empty() && line.back() == '\r') line.pop_back();
			if (!line.empty()) knownKillmoves.insert(Lower(line));
		}
		spdlog::info("[VictoryEncore] killmove event table: {} entries", knownKillmoves.size());
	}

	bool ShowcasePlayerKillIntercept(RE::Actor* a_player, RE::Actor* a_attacker)
	{
		return Showcase::Get().NotifyPlayerDefeated(a_player, a_attacker);
	}

	void Showcase::ResolveForms()
	{
		humanoidKeyword = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("ActorTypeHumanoid");
		LDAAnimationClock::Get().SetOAR(LDAAnimationClock::Get().OARApi());
		LDAAnimationClock::Get().Install();
		ParticipantGuard::Get().InstallPlayerKillIntercept(&ShowcasePlayerKillIntercept);
		if (!deathSink) {
			deathSink = new DeathEventSink();
			if (auto* es = RE::ScriptEventSourceHolder::GetSingleton()) {
				es->AddEventSink<RE::TESDeathEvent>(deathSink);
			}
		}
		if (!hitSink) {
			hitSink = new HitEventSink();
			if (auto* es = RE::ScriptEventSourceHolder::GetSingleton()) {
				es->AddEventSink<RE::TESHitEvent>(hitSink);
			}
		}
	}

	void Showcase::Initialize()
	{
		Settings::Get().Load();
		LoadKillmoveTable();
		LDACatalog::Get().Load(Settings::Get().ldaRoot);
		GoroshiCatalog::Get().Load();
		ResolveForms();
		if (::GetModuleHandleW(L"DanceStudio.dll")) {
			spdlog::warn("[VictoryEncore] LDA:R runtime (DanceStudio.dll) is loaded; its camera "
			             "and session logic will fight ours - disable the LDA:R plugin if dance "
			             "or camera behaves oddly");
		}
		MusicCatalog::Get().Refresh(Settings::Get());
		HUDGate::Get().Register();
		BuildSongView();
		LDACatalog::Get().WarmIntroCache();
	}

	void Showcase::BuildSongView()
	{
		songView.clear();
		const auto& classicSongs = GoroshiCatalog::Get().Entries();
		std::error_code ec;
		const bool classicAnims =
			std::filesystem::is_directory("Data\\meshes\\actors\\character\\animations\\Lets_dance_again", ec) ||
			std::filesystem::is_directory("..\\Data\\meshes\\actors\\character\\animations\\Lets_dance_again", ec);
		const bool hasLdaR = DancePlayback::Get().Available() && !LDACatalog::Get().Entries().empty();
		const bool hasClassic = classicAnims && !classicSongs.empty();
		if (hasLdaR) {
			danceMode = DanceMode::kLdaR;
			songView = LDACatalog::Get().Entries();
		} else if (hasClassic) {
			danceMode = DanceMode::kGoroshi;
		} else {
			danceMode = DanceMode::kNone;
		}
		// Both catalogs are selectable in the menu: LDA:R OAR packages and
		// the classic Lets Dance Again (FNIS / ldaNNN) animations.
		if (hasClassic) {
			songView.reserve(songView.size() + classicSongs.size());
			for (const auto& g : classicSongs) {
				LDASong view;
				view.token = g.token;
				view.title = g.title;
				view.duration = g.duration;
				view.packageKind = "fnis";
				view.classic = true;
				songView.push_back(std::move(view));
			}
		}
		spdlog::info("[VictoryEncore] dance catalog: LDA:R={} classic={} ({} songs selectable)",
			hasLdaR, hasClassic, songView.size());
	}

	Showcase::DanceMode Showcase::ActiveSongMode() const noexcept
	{
		return currentSong && currentSong->classic ? DanceMode::kGoroshi : DanceMode::kLdaR;
	}

	float Showcase::FinalizeIntro(float a_detected, float a_duration) const
	{
		// Intro is the kill-replay window. Audio analysis can return a
		// 0.65 s intro (far too short for a killmove); give replays a minimum
		// 3.5 s window when a plan exists, and cap at 15 s so the dance never
		// waits too long. Always strictly inside the song.
		const float maxIntro = (std::max)(0.0f, a_duration - 1.0f);
		float intro = (std::clamp)(a_detected, 0.0f, maxIntro);
		if (intro > 0.01f && intro < 3.5f) intro = (std::min)(3.5f, maxIntro);
		if (intro > 15.0f) intro = 15.0f;
		return intro;
	}

	void Showcase::OnSettingsChanged()
	{
		ResolveForms();
		LDAAudio::Get().SetVolume(Settings::Get().VolumeRatio());
		GoroshiAudio::Get().SetVolume(Settings::Get().VolumeRatio());
		LDACatalog::Get().Load(Settings::Get().ldaRoot);
		BuildSongView();
		spdlog::info("[VictoryEncore] settings applied: player={} follower={} npc={} volume={}% maxDancers={}",
			Settings::Get().playerVictory, Settings::Get().followerVictory,
			Settings::Get().npcVictory, Settings::Get().musicVolumePct,
			Settings::Get().maxDancers);
	}

	void Showcase::Reset()
	{
		Abort();
		StopPreview();
		victoryArmed = false;
		combatEndTimer = 0.0f;
		lastPartyKillTime = -100.0f;
		roster.clear();
		captured.clear();
		recentActions.clear();
		lastVictim.reset();
		lastFollowerKiller.reset();
		lastPartyKiller.reset();
		lastAllyCombatant.reset();
		killCount = 0;
		plan.clear();
		segmentTimes.clear();
		planIndex = 0;
		lastDanceToken = 0;
	}

	bool Showcase::IsKillmoveEvent(const char* a_event) const
	{
		if (!a_event || !*a_event) return false;
		const std::string low = Lower(a_event);
		if (!knownKillmoves.contains(low)) return false;
		return low.find("killmove") != std::string::npos ||
		       low.find("killingblow") != std::string::npos ||
		       low.find("decapitat") != std::string::npos;
	}

	bool Showcase::IsNormalAttackEvent(const char* a_event) const
	{
		if (!a_event || !*a_event) return false;
		const std::string low = Lower(a_event);
		// Match any attack-related animation graph event, not just a fixed
		// list of vanilla prefixes: combat mods (OAR/CGO/etc.) emit names
		// like "Attack", "Swing", "PowerAttack", "2HMAttack", "Cast", etc.
		// Missed events left `recentActions` / `captured` empty and silently
		// disabled the intro kill replay.
		// Attack end/release events (attackStop, AttackRelease, ...) are not
		// a replayable swing: keep only the start / strike events.
		if (low.find("stop") != std::string::npos ||
			low.find("release") != std::string::npos ||
			low.find("end") != std::string::npos ||
			low.find("exit") != std::string::npos) {
			return false;
		}
		static const char* kTokens[] = {
			"attack", "swing", "melee", "slash", "thrust", "bash",
			"cast", "spell", "bow", "crossbow", "kill", "finisher", "strike"
		};
		for (const char* t : kTokens) {
			if (low.find(t) != std::string::npos) return true;
		}
		return false;
	}

	bool Showcase::ShouldCaptureFrom(RE::Actor* a_actor) const
	{
		if (!a_actor) return false;
		const auto& cfg = Settings::Get();
		if (a_actor == RE::PlayerCharacter::GetSingleton()) return cfg.playerVictory;
		if (a_actor->IsPlayerTeammate()) return cfg.followerVictory || cfg.npcVictory;
		if (cfg.npcVictory && lastAllyCombatant.get() == a_actor) return true;
		// Never capture enemy actions: only winner-side actions are replayed.
		return false;
	}

	// Which actors qualify as a showcase winner under the current settings:
	// the player (PlayerVictory on), party followers (FollowerVictory or
	// NpcVictory on) and allied NPCs / an NPC winner killing the player
	// (NpcVictory on).
	bool Showcase::IsEnabledWinner(RE::Actor* a_actor) const
	{
		if (!a_actor) return false;
		const auto& cfg = Settings::Get();
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (a_actor == player) return cfg.playerVictory;
		if (a_actor->IsPlayerTeammate()) return cfg.followerVictory || cfg.npcVictory;
		return cfg.npcVictory;
	}

	void Showcase::EnsureSink(RE::Actor* a_actor)
	{
		if (!a_actor || sinks.contains(a_actor)) return;
		auto* animSink = new AnimEventSink(a_actor);
		if (a_actor->AddAnimationGraphEventSink(animSink)) {
			sinks.emplace(a_actor, animSink);
		} else {
			delete animSink;
		}
	}

	void Showcase::RecordAction(const char* a_event, RE::Actor* a_performer)
	{
		if (!a_event || !*a_event || !a_performer || phase != Phase::kIdle || previewMode) return;
		const auto& cfg = Settings::Get();
		if (!cfg.playerVictory && !cfg.followerVictory && !cfg.npcVictory) return;
		const bool finisher = IsKillmoveEvent(a_event);
		const bool attack = !finisher && IsNormalAttackEvent(a_event);
		if (!finisher && !attack) return;
		const std::string name(a_event);
		constexpr float kRecentWindow = 5.0f;
		// Keep only the latest action per actor; kills are bound to whichever
		// event the winner just performed (killmove first, else the blow).
		// A freshly captured killmove is never overwritten by the ordinary
		// swing events that follow inside the same kill animation.
		recentActions.erase(std::remove_if(recentActions.begin(), recentActions.end(),
			[&](const CapturedAction& c) {
				const bool sameActor = c.holder.get() == a_performer;
				const bool keepFreshFinisher = sameActor && c.finisher && !finisher &&
					(clock - c.timestamp) < 1.5f;
				if (sameActor) return !keepFreshFinisher;
				return (clock - c.timestamp) > kRecentWindow;
			}),
			recentActions.end());
		if (recentActions.size() >= 32) recentActions.erase(recentActions.begin());
		CapturedAction recent;
		recent.event = name;
		recent.finisher = finisher;
		recent.timestamp = clock;
		recent.holder = RE::NiPointer<RE::Actor>{ a_performer };
		recent.performer = RE::NiPointer<RE::Actor>{ a_performer };
		recentActions.push_back(recent);

		if (!ShouldCaptureFrom(a_performer)) return;
		if (!captured.empty() && captured.back().event == name &&
			captured.back().performer.get() == a_performer) {
			return;
		}
		CapturedAction item = recent;
		if (finisher && a_performer->IsDead()) {
			if (auto* killer = a_performer->GetKiller()) {
				item.performer = RE::NiPointer<RE::Actor>{ killer };
			}
		}
		if (captured.size() >= kMaxCaptured) captured.erase(captured.begin());
		captured.push_back(std::move(item));
		if (a_performer->IsPlayerTeammate()) {
			lastFollowerKiller = RE::NiPointer<RE::Actor>{ a_performer };
		}
		static float g_lastCaptureLog{ -100.0f };
		static int g_captureLogCount{ 0 };
		if (g_captureLogCount < 5 || clock - g_lastCaptureLog >= 5.0f) {
			++g_captureLogCount;
			g_lastCaptureLog = clock;
			spdlog::info("[VictoryEncore] captured {}: '{}' from '{}' (total {})",
				finisher ? "finisher" : "attack", name, a_performer->GetName(), captured.size());
		}
		spdlog::debug("[VictoryEncore] captured {}: {} ({})",
			finisher ? "finisher" : "attack", name, a_performer->GetName());
	}

	// Called for every actor death. A kill by an enabled winner becomes the
	// kill-replay material: the exact killing animation that winner performed
	// (killmove finisher when captured, otherwise their last attack).
	void Showcase::NotifyWinnerKill(RE::Actor* a_killer, RE::Actor* a_victim)
	{
		if (!a_killer || !a_victim || a_killer == a_victim) return;
		if (phase != Phase::kIdle || previewMode) return;
		if (!IsEnabledWinner(a_killer)) return;
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (player) {
			// Hostile NPC winners only count when they actually killed the
			// player (NPC showcase); random enemy-vs-enemy kills are ignored.
			if (a_killer->IsHostileToActor(player) && a_victim != player) return;
			// Ignore kills from unrelated fights far away from the player.
			const float radius = Settings::Get().enemySearchRadius;
			if (a_killer->GetPosition().GetSquaredDistance(player->GetPosition()) >
				radius * radius) {
				return;
			}
		}
		const auto window = 8.0f;
		const CapturedAction* finisher = nullptr;
		const CapturedAction* latest = nullptr;
		for (const auto& c : recentActions) {
			if (c.holder.get() != a_killer) continue;
			if ((clock - c.timestamp) > window) continue;
			if (c.finisher) {
				if (!finisher || c.timestamp > finisher->timestamp) finisher = &c;
			}
			if (!latest || c.timestamp > latest->timestamp) latest = &c;
		}
		const CapturedAction* best = finisher ? finisher : latest;
		CapturedAction item;
		if (best) {
			item.event = best->event;
			item.finisher = best->finisher;
		} else {
			// No graph event was captured for this killer (e.g. a scripted
			// kill or a combat mod that emits no vanilla Attack* tag). Queue
			// the vanilla attack start so the intro still shows the winner
			// striking instead of skipping the replay entirely.
			item.event = "attackStart";
			item.finisher = false;
			spdlog::info("[VictoryEncore] winner kill by '{}' on '{}': no attack event "
			             "captured; using generic '{}' replay",
				a_killer->GetName(), a_victim->GetName(), item.event);
		}
		item.kill = true;
		item.timestamp = clock;
		item.holder = RE::NiPointer<RE::Actor>{ a_killer };
		item.performer = RE::NiPointer<RE::Actor>{ a_killer };
		item.victim = RE::NiPointer<RE::Actor>{ a_victim };
		// Replacing an equal trailing entry avoids duplicate replays when the
		// same killmove kills several enemies in one swing.
		spdlog::info("[VictoryEncore] winner kill recorded: winner='{}' victim='{}' event='{}'{}",
			a_killer->GetName(), a_victim->GetName(), item.event,
			item.finisher ? " (killmove)" : "");
		if (!captured.empty() && captured.back().kill &&
			captured.back().event == item.event &&
			captured.back().performer.get() == a_killer &&
			(clock - captured.back().timestamp) < 0.75f) {
			captured.back().timestamp = clock;
			captured.back().victim = item.victim;
		} else {
			if (captured.size() >= kMaxCaptured) captured.erase(captured.begin());
			captured.push_back(std::move(item));
		}
	}

	void Showcase::NotifyDeathFallback(RE::Actor* a_dying, RE::Actor* a_killer)
	{
		if (!a_dying || !a_killer || a_dying == a_killer) return;
		// Both TESDeathEvent and the corpse scan can observe the same death.
		// First one wins, so the kill is attributed and replayed only once.
		if (!processedDeaths.insert(a_dying->GetFormID()).second) return;
		auto* player = RE::PlayerCharacter::GetSingleton();
		// Hostility on the dying actor may already be cleared at death;
		// IsInCombat lingers and is the reliable combat anchor.
		const bool combatRelated = a_dying->IsInCombat() ||
			a_killer->IsInCombat() ||
			a_dying->IsHostileToActor(player) ||
			a_killer->IsHostileToActor(a_dying);
		if (!combatRelated) return;
		NotifyWinnerKill(a_killer, a_dying);
		if (a_killer == player || a_killer->IsPlayerTeammate()) {
			// Mirror NotifyPartyKill's bookkeeping without touching killCount
			// (the corpse scan owns that tally, so no double counting).
			lastPartyKillTime = clock;
			lastPartyKiller = RE::NiPointer<RE::Actor>{ a_killer };
			victoryArmed = true;
			combatEndTimer = 0.0f;
			if (a_killer == player) ++playerKills;
			else ++followerKills[a_killer->GetFormID()];
			spdlog::info("[VictoryEncore] death attributed: killer='{}' victim='{}' captured={}",
				a_killer->GetName(), a_dying->GetName(), captured.size());
		}
	}

	void Showcase::NotifyFollowerKill(RE::Actor* a_follower)
	{
		if (!a_follower || phase != Phase::kIdle) return;
		lastFollowerKiller = RE::NiPointer<RE::Actor>{ a_follower };
	}

	void Showcase::NotifyPartyKill(RE::Actor* a_killer)
	{
		if (!a_killer || phase != Phase::kIdle || previewMode) return;
		++killCount;
		// Per-actor kill tallies for the center-rights decision.
		if (auto* player = RE::PlayerCharacter::GetSingleton()) {
			if (a_killer == player) ++playerKills;
			else if (a_killer->IsPlayerTeammate()) ++followerKills[a_killer->GetFormID()];
		}
		lastPartyKillTime = clock;
		lastPartyKiller = RE::NiPointer<RE::Actor>{ a_killer };
		victoryArmed = true;
		combatEndTimer = 0.0f;
		if (a_killer == RE::PlayerCharacter::GetSingleton()) playerEngaged = true;
		if (a_killer->IsPlayerTeammate()) {
			lastFollowerKiller = RE::NiPointer<RE::Actor>{ a_killer };
			engagedFollowers.insert(a_killer);
		}
		spdlog::debug("[VictoryEncore] party kill #{} by '{}'", killCount, a_killer->GetName());
	}

	void Showcase::AddHitDamage(RE::Actor* a_cause, RE::Actor* a_target, float a_damage)
	{
		if (!a_cause || !a_target || a_damage <= 0.0f) return;
		// Only hits that land on non-party actors during the encounter count;
		// party-damage (heals, friendly fire on allies) is ignored.
		if (phase != Phase::kIdle || previewMode) return;
		if (a_target == RE::PlayerCharacter::GetSingleton() || a_target->IsPlayerTeammate()) return;
		if (a_cause == RE::PlayerCharacter::GetSingleton()) {
			playerDamage += a_damage;
		} else if (a_cause->IsPlayerTeammate()) {
			followerDamage[a_cause->GetFormID()] += a_damage;
		}
	}

	bool Showcase::IsHumanoid(RE::Actor* a_actor) const
	{
		if (!a_actor) return false;
		auto* race = a_actor->GetRace();
		if (!race) return false;
		if (humanoidKeyword && race->HasKeyword(humanoidKeyword)) return true;
		return race->HasKeywordString("ActorTypeHumanoid");
	}

	// A "powerful" unit: level >= player level + configured gap. Defeating
	// one qualifies the encounter for the victory encore even when the
	// hostile group is small (solo boss fights count as victories).
	bool Showcase::IsPowerfulEnemy(const RE::Actor* a_enemy, const RE::Actor* a_player) const
	{
		const auto& cfg = Settings::Get();
		if (!a_enemy || !a_player || cfg.strongEnemyLevelGap <= 0) return false;
		return static_cast<int>(a_enemy->GetLevel()) >=
			static_cast<int>(a_player->GetLevel()) + cfg.strongEnemyLevelGap;
	}

	bool Showcase::HasActiveHostile(RE::Actor* a_center, float a_radius) const
	{
		if (!a_center) return false;
		const auto* processLists = RE::ProcessLists::GetSingleton();
		if (!processLists) return false;
		const auto followers = CollectFollowers();
		const auto sqRadius = a_radius * a_radius;
		const auto origin = a_center->GetPosition();
		for (auto& handle : processLists->highActorHandles) {
			auto* actor = handle.get().get();
			if (!actor || actor == a_center || actor->IsDead() || actor->IsDisabled()) continue;
			if (!actor->IsInCombat()) continue;
			if (actor->GetPosition().GetSquaredDistance(origin) > sqRadius) continue;
			bool hostile = actor->IsHostileToActor(a_center);
			if (!hostile) {
				for (const auto& fh : followers) {
					if (auto* f = const_cast<RE::Actor*>(fh.get()); f && actor->IsHostileToActor(f)) {
						hostile = true;
						break;
					}
				}
			}
			if (!hostile) continue;
			const auto* target = actor->GetActorRuntimeData().currentCombatTarget.get().get();
			if (!target) continue;
			const bool targetsParty = target == a_center ||
				target->IsPlayerTeammate() ||
				lastAllyCombatant.get() == target;
			if (targetsParty) return true;
		}
		return false;
	}

	std::vector<RE::NiPointer<RE::Actor>> Showcase::CollectFollowers() const
	{
		std::vector<RE::NiPointer<RE::Actor>> out;
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* processLists = RE::ProcessLists::GetSingleton();
		if (!player || !processLists) return out;
		const auto playerPos = player->GetPosition();
		constexpr float kFollowerRadius = 3000.0f;
		const float sqRadius = kFollowerRadius * kFollowerRadius;
		for (auto& handle : processLists->highActorHandles) {
			auto ptr = handle.get();
			auto* actor = ptr.get();
			if (!actor || actor == player || actor->IsDead() || actor->IsDisabled()) continue;
			const bool inParty = actor->IsPlayerTeammate() ||
				(actor->GetActorRuntimeData().currentCombatTarget.get().get() != nullptr &&
				 actor->IsInCombat() && !actor->IsHostileToActor(player));
			if (!inParty) continue;
			if (actor->GetPosition().GetSquaredDistance(playerPos) <= sqRadius) {
				out.push_back(std::move(ptr));
			}
		}
		return out;
	}

	std::vector<std::string> Showcase::GetFollowerNames() const
	{
		std::vector<std::string> out;
		for (const auto& handle : CollectFollowers()) {
			if (auto* actor = handle.get()) {
				if (const char* name = actor->GetName(); name && *name) {
					out.emplace_back(name);
				}
			}
		}
		std::sort(out.begin(), out.end());
		out.erase(std::unique(out.begin(), out.end()), out.end());
		return out;
	}

	void Showcase::BeginEncounter(RE::Actor* a_actor)
	{
		if (!a_actor) return;
		captured.clear();
		recentActions.clear();
		roster.clear();
		killCount = 0;
		rosterPeak = 0;
		killedStrongEnemy = false;
		playerKills = 0;
		playerDamage = 0.0f;
		followerKills.clear();
		followerDamage.clear();
		processedDeaths.clear();
		lastVictim.reset();
		playerEngaged = false;
		engagedFollowers.clear();
		engagedAllies.clear();
		const auto followers = CollectFollowers();
		auto* processLists = RE::ProcessLists::GetSingleton();
		if (processLists) {
			const auto sqRadius = Settings::Get().enemySearchRadius * Settings::Get().enemySearchRadius;
			const auto origin = a_actor->GetPosition();
			for (auto& handle : processLists->highActorHandles) {
				auto ptr = handle.get();
				auto* actor = ptr.get();
				if (!actor || actor == a_actor || actor->IsDead() || actor->IsPlayerTeammate()) continue;
				if (!actor->IsInCombat()) continue;
				if (actor->GetPosition().GetSquaredDistance(origin) > sqRadius) continue;
				bool hostileToParty = actor->IsHostileToActor(a_actor);
				for (const auto& fh : followers) {
					if (auto* f = const_cast<RE::Actor*>(fh.get()); f && actor->IsHostileToActor(f)) {
						hostileToParty = true;
						break;
					}
				}
				if (!hostileToParty) continue;
				roster.push_back(std::move(ptr));
				EnsureSink(actor);
			}
		}
		rosterPeak = static_cast<int>(roster.size());
		for (const auto& handle : roster) {
			if (auto* enemy = handle.get(); enemy && IsPowerfulEnemy(enemy, a_actor)) {
				killedStrongEnemy = true;
				break;
			}
		}
		spdlog::info("[VictoryEncore] encounter started, engaged roster={} (peak {}) strong={}",
			roster.size(), rosterPeak, killedStrongEnemy);
	}

	void Showcase::TrackDeaths(RE::Actor* a_actor)
	{
		if (!a_actor) return;
		for (auto it = roster.begin(); it != roster.end();) {
			auto* actor = it->get();
			if (!actor) {
				it = roster.erase(it);
				continue;
			}
			if (actor->IsDead()) {
				++killCount;
				// Corpse-scan fallback: if TESDeathEvent never delivered a
				// killer (or wasn't dispatched at all), attribute the kill
				// here so the intro replay still has the winner's animation.
				if (auto* killer = actor->GetKiller()) {
					NotifyDeathFallback(actor, killer);
				}
				if (IsPowerfulEnemy(actor, RE::PlayerCharacter::GetSingleton())) {
					killedStrongEnemy = true;
					spdlog::info("[VictoryEncore] powerful unit defeated: '{}' (level {})",
						actor->GetName(), actor->GetLevel());
				}
				lastVictim = *it;
				it = roster.erase(it);
				continue;
			}
			const auto sqRadius = Settings::Get().enemySearchRadius * Settings::Get().enemySearchRadius;
			if (actor->GetPosition().GetSquaredDistance(a_actor->GetPosition()) > sqRadius * 4.0f) {
				it = roster.erase(it);
				continue;
			}
			++it;
		}
	}

	void Showcase::BuildMontagePlan(float a_introLength)
	{
		const auto& cfg = Settings::Get();
		plan.clear();
		segmentTimes.clear();
		if (a_introLength <= 0.01f || captured.empty()) {
			spdlog::info("[VictoryEncore] no captured kill action; intro will play no replay");
			return;
		}
		// Replay content = the enabled winner's kill animations only:
		//   1. kill-bound entries (winner's exact killing move / blow)
		//   2. killmove finishers if no kill was bound
		//   3. the lead winner's own captured actions as last resort
		std::vector<CapturedAction> source;
		for (const auto& c : captured) {
			if (c.kill) source.push_back(c);
		}
		if (source.empty()) {
			for (const auto& c : captured) {
				if (c.finisher) source.push_back(c);
			}
		}
		if (source.empty()) {
			for (const auto& c : captured) {
				if (c.performer.get() == winner.get()) source.push_back(c);
			}
		}
		// Last resort: any captured action performed by an enabled winner
		// (teammates / allied NPCs). A party-side kill animation is always
		// better than an intro without a replay.
		if (source.empty()) {
			for (const auto& c : captured) {
				if (IsEnabledWinner(c.performer.get())) source.push_back(c);
			}
		}
		if (source.empty()) {
			spdlog::info("[VictoryEncore] no winner kill animation captured; intro stays on the dance");
			return;
		}
		const auto scheduled = PlanIntroReplay(source, a_introLength,
			cfg.finisherPriority, [](const CapturedAction& a) { return a.finisher || a.kill; });
		plan.reserve(scheduled.actions.size());
		for (const auto& item : scheduled.actions) {
			plan.push_back(source[item.sourceIndex]);
		}
		segmentTimes = scheduled.startTimes;
		const std::size_t killCountPlan = std::count_if(source.begin(), source.end(),
			[](const CapturedAction& a) { return a.kill; });
		const std::size_t finisherCount = std::count_if(source.begin(), source.end(),
			[](const CapturedAction& a) { return a.finisher; });
		spdlog::info("[VictoryEncore] intro replay plan: intro={:.2f}s / {} segments, "
		             "winnerKills={} finishers={}",
			a_introLength, plan.size(), killCountPlan, finisherCount);
		for (const auto& item : plan) {
			spdlog::debug("[VictoryEncore] replay entry: winner='{}' event='{}' finisher={} kill={}",
				item.performer.get() ? item.performer.get()->GetName() : "?",
				item.event, item.finisher, item.kill);
		}
	}

	void Showcase::StartShowcase(RE::Actor* a_winner, bool a_npcMode)
	{
		if (!a_winner || a_winner->IsDead()) return;
		StartShowcaseGroup({ a_winner }, a_npcMode);
	}

	void Showcase::StartShowcaseGroup(const std::vector<RE::Actor*>& a_winners, bool a_npcMode)
	{
		const auto& cfg = Settings::Get();
		RE::Actor* lead = nullptr;
		for (auto* w : a_winners) {
			if (w && !w->IsDead()) {
				lead = w;
				break;
			}
		}
		if (!lead) return;
		const LDASong* song = nullptr;
		currentGoroshi = nullptr;
		currentFacialTrack = FacialTrack{};
		currentCameraTrack = CameraTrack{};
		if (songView.empty()) {
			spdlog::error("[VictoryEncore] neither LDA (Dance Studio) nor classic Lets Dance Again "
			              "is installed; skipping showcase");
			return;
		}
		if (cfg.danceToken > 0) {
			auto it = std::find_if(songView.begin(), songView.end(),
				[&](const LDASong& v) { return v.token == cfg.danceToken; });
			if (it != songView.end()) song = &*it;
		}
		if (!song) {
			// Avoid repeating the last song when more than one is available.
			static thread_local std::mt19937 rng{ std::random_device{}() };
			std::vector<const LDASong*> pool;
			for (const auto& v : songView) {
				if (v.token != lastDanceToken) pool.push_back(&v);
			}
			if (pool.empty()) pool.push_back(&songView.front());
			song = pool[std::uniform_int_distribution<std::size_t>(0, pool.size() - 1)(rng)];
		}
		const bool classic = song->classic;
		if (classic) {
			currentGoroshi = GoroshiCatalog::Get().ByToken(song->token);
			if (!currentGoroshi) return;
		} else {
			const auto* lda = LDACatalog::Get().ByToken(song->token);
			if (lda) {
				currentFacialTrack = LDACatalog::Get().LoadFacial(*lda);
				currentCameraTrack = LDACatalog::Get().LoadCamera(*lda);
			}
		}
		// Custom music replaces the dance package's music.wav (LDA:R route only;
		// the classic FNIS route has no clip/audio clock binding).
		const bool customMusic = cfg.useCustomMusic && !classic;

		// Intro replay length: per-song audio-detected intro when enabled,
		// otherwise the configured fixed duration. FinalizeIntro guarantees
		// a usable replay window strictly inside the song.
		float intro = cfg.introReplaySeconds;
		if (cfg.detectSongIntro && !classic) {
			intro = LDACatalog::Get().IntroSeconds(*song, intro);
		}
		introEnd = FinalizeIntro(intro, song->duration);
		songDuration = song->duration;
		currentSong = song;
		lastDanceToken = song->token;

		StopPreview();
		RestoreCamera();
		winner = RE::NiPointer<RE::Actor>{ lead };
		npcMode = a_npcMode;
		BuildMontagePlan(introEnd);
		planIndex = 0;
		musicTimer = 0.0f;
		lastMusicPos = 0.0f;
		// Phase boundary: [0, introEnd) is the intro (kill replay only, no
		// OAR dance idle yet); [introEnd, songDuration) is the main song.
		phase = (introEnd > 0.01f && !plan.empty()) ? Phase::kIntro : Phase::kDance;
		phaseTime = 0.0f;

		// 1-10 person formation: winners + configured dance partners are the
		// add-order candidate pool; AddStagePerformers fixes the C actor first.
		std::vector<RE::NiPointer<RE::Actor>> performers;
		for (auto* w : a_winners) {
			if (w && !w->IsDead()) {
				performers.push_back(RE::NiPointer<RE::Actor>{ w });
			}
		}
		if (!npcMode && cfg.addPartners && !cfg.dancePartners.empty()) {
			for (const auto& handle : CollectFollowers()) {
				auto* f = handle.get();
				if (f && std::find(cfg.dancePartners.begin(), cfg.dancePartners.end(),
					std::string(f->GetName())) != cfg.dancePartners.end()) {
					performers.push_back(handle);
				}
			}
		}
		while (performers.size() > static_cast<std::size_t>(cfg.maxDancers)) {
			performers.pop_back();
		}
		// Center rights (C位): decided once, at showcase start, from the whole
		// encounter's tallies — a follower takes the C position only with
		// STRICTLY more kills or strictly more damage than the player; ties
		// keep the player at C (stable, no repeated switching). Never
		// re-evaluated while the show runs.
		RE::Actor* centerOverride = nullptr;
		if (!npcMode) {
			auto* player = RE::PlayerCharacter::GetSingleton();
			int bestKills = -1;
			float bestDamage = -1.0f;
			RE::Actor* best = nullptr;
			for (const auto& handle : performers) {
				auto* f = handle.get();
				if (!f || f == player || !f->IsPlayerTeammate()) continue;
				const auto fk = followerKills.find(f->GetFormID());
				const auto fd = followerDamage.find(f->GetFormID());
				const int kills = fk != followerKills.end() ? fk->second : 0;
				const float damage = fd != followerDamage.end() ? fd->second : 0.0f;
				if (kills > playerKills || damage > playerDamage) {
					if (kills > bestKills || (kills == bestKills && damage > bestDamage)) {
						best = f;
						bestKills = kills;
						bestDamage = damage;
					}
				}
			}
			if (best) centerOverride = best;
			spdlog::info("[VictoryEncore] center rights: player kills={} damage={:.0f}; "
			             "best follower '{}' kills={} damage={:.0f}; C='{}'",
				playerKills, playerDamage,
				best ? best->GetName() : "(none)",
				(std::max)(bestKills, 0), (std::max)(bestDamage, 0.0f),
				centerOverride ? centerOverride->GetName() : (player ? player->GetName() : "(none)"));
			// When the follower takes C the player still dances as a partner.
			if (centerOverride && player && !player->IsDead()) {
				if (std::find_if(performers.begin(), performers.end(),
					[&](const RE::NiPointer<RE::Actor>& h) { return h.get() == player; }) ==
					performers.end()) {
					performers.push_back(RE::NiPointer<RE::Actor>{ player });
				}
			}
		}
		AddStagePerformers(performers, centerOverride);
		CaptureStageBackup();
		// All participants become invulnerable the moment the encore starts:
		// no damage, death, knockback, grabs, paralysis or AI/scene swap.
		// In NPC mode the (defeated) player is a spectator and protected too.
		{
			std::vector<RE::NiPointer<RE::Actor>> guardList = stagePerformers;
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (npcMode && player && !player->IsDead()) {
				guardList.emplace_back(RE::NiPointer<RE::Actor>{ player });
			}
			ParticipantGuard::Get().Protect(guardList);
		}
		// Stage options (sheathe + unequip weapons/arrows/shield, stop combat,
		// disable AI, hide HUD) apply the moment the encore triggers - not at
		// the intro -> dance transition - so the player and every partner put
		// their weapons away as soon as the victory encore starts. The intro
		// kill replay still plays because it drives the winner's animation
		// graph events (no equipped weapon required); it fires after a short
		// settle delay in UpdateIntro. Doing the equipment change here also
		// means nothing re-equips mid-dance and interrupts the choreography.
		ApplyStageOptions();
		LockControls();

		bool playing = false;
		if (customMusic) {
			const auto* track = MusicCatalog::Get().Select(cfg.customMusicFile);
			playing = track && LDAAudio::Get().Load(track->path) &&
				LDAAudio::Get().Play(cfg.VolumeRatio());
			if (!playing) {
				spdlog::warn("[VictoryEncore] custom music '{}' unavailable; falling back to the "
				             "dance package's own music", cfg.customMusicFile);
			}
		}
		if (!playing) {
			playing = classic
				? GoroshiAudio::Get().Load(*currentGoroshi) && GoroshiAudio::Get().Play(cfg.VolumeRatio())
				: LDAAudio::Get().Load(LDACatalog::Get().MusicPath(*song)) &&
				  LDAAudio::Get().Play(cfg.VolumeRatio());
		}
		if (!playing) {
			Abort();
			return;
		}
		// Custom music drives the intro length: analyze the custom track
		// itself (not the dance package's music) so the intro replay ends
		// exactly when the custom intro ends. Falls back to the dance
		// package's detected intro when the custom track yields no cue.
		if (customMusic && cfg.detectSongIntro) {
			if (const auto* track = MusicCatalog::Get().Select(cfg.customMusicFile)) {
				float intro = track->cue.detected ? track->cue.introEnd : 0.0f;
				if (intro <= 0.01f) {
					try {
						MusicAnalyzer::Get().Analyze(track->path, track->name);
						const auto cue = MusicAnalyzer::Get().Cue();
						if (cue.detected) intro = cue.introEnd;
					} catch (...) {
					}
				}
				if (intro > 0.01f) {
					introEnd = FinalizeIntro(intro, songDuration);
					BuildMontagePlan(introEnd);
					planIndex = 0;
					phase = (introEnd > 0.01f && !plan.empty()) ? Phase::kIntro : Phase::kDance;
					spdlog::info("[VictoryEncore] custom track intro: {:.2f}s; replay plan rebuilt", introEnd);
				}
			}
		}
		// The choreography starts together with the music: dancers begin the
		// OAR dance idle during the intro while the captured kill replays are
		// fired on top of it at their scheduled times.
		ApplyStageOptions();
		BeginDanceStage();
		// Now-playing HUD: dance song title, or "Default Music" when
		// VictoryEncore's custom/default music replaces the dance track.
		SMFMenu::SetNowPlaying(customMusic ? I18n::T(I18n::Str::DefaultMusic) : song->title.c_str());

		spdlog::info("[VictoryEncore] SHOWCASE START: winners={} lead='{}' npcMode={} kills={} "
		             "song='{}' token={} mode={} phase={} intro=[0.00,{:.2f})s duration={:.2f}s "
		             "segments={} dancers={} facial={} cameraTrack={} customMusic={}",
			a_winners.size(), lead->GetName(), npcMode, killCount, song->title, song->token,
			classic ? "FNIS" : "LDA:R",
			phase == Phase::kIntro ? "INTRO" : "DANCE",
			introEnd, songDuration, plan.size(), stagePerformers.size(),
			currentFacialTrack.Valid(), currentCameraTrack.Valid(), customMusic);
	}

	void Showcase::StartNPCShowcase(RE::Actor* a_killer)
	{
		const auto& cfg = Settings::Get();
		if (!cfg.npcVictory || !a_killer) return;
		if (phase != Phase::kIdle || previewMode) {
			spdlog::info("[VictoryEncore] NPC showcase for killer '{}' skipped "
			             "(show phase={} preview={})", a_killer->GetName(),
				static_cast<int>(phase), previewMode);
			return;
		}
		spdlog::info("[VictoryEncore] NPC victory showcase: killer='{}' takes the stage",
			a_killer->GetName());
		StartShowcase(a_killer, true);
	}

	bool Showcase::NotifyPlayerDefeated(RE::Actor* a_player, RE::Actor* a_attacker)
	{
		const auto& cfg = Settings::Get();
		if (!cfg.npcVictory) return false;
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || a_player != player || !a_attacker || a_attacker == player) return false;
		if (phase != Phase::kIdle || previewMode) return false;
		// The fatal blow never lands: the player survives and the killer NPC
		// takes the stage for its own victory encore (kill replay of the
		// blow that almost ended the player included when available).
		if (auto* av = player->AsActorValueOwner()) {
			const float base = av->GetBaseActorValue(RE::ActorValue::kHealth);
			if (base > 0.0f) {
				av->SetActorValue(RE::ActorValue::kHealth, std::max(base * 0.5f, 25.0f));
			}
		}
		player->SetLifeState(RE::ACTOR_LIFE_STATE::kAlive);
		EnsureSink(a_attacker);
		spdlog::info("[VictoryEncore] player defeat intercepted: killer='{}' "
		             "(NPC victory showcase)", a_attacker->GetName());
		NotifyWinnerKill(a_attacker, player);
		StartNPCShowcase(a_attacker);
		return true;
	}

	// Stage cast: the center actor (C position) plus the other winners and
	// configured dance partners (capped by maxDancers). Everyone is moved to
	// the MMD Stage platform: C at the stage centre facing the audience, the
	// others on the surrounding ring.
	void Showcase::AddStagePerformers(const std::vector<RE::NiPointer<RE::Actor>>& a_actors,
		RE::Actor* a_center)
	{
		ClearStagePerformers();
		const auto& cfg = Settings::Get();
		auto* player = RE::PlayerCharacter::GetSingleton();
		RE::Actor* centerActor = nullptr;
		if (a_center && !a_center->IsDead() && !a_center->IsDisabled()) centerActor = a_center;
		if (!centerActor) centerActor = (!npcMode && player && !player->IsDead()) ? player : nullptr;
		if (!centerActor) {
			for (const auto& handle : a_actors) {
				if (auto* a = handle.get(); a && !a->IsDead()) { centerActor = a; break; }
			}
		}
		if (!centerActor) return;

		const std::size_t limit = static_cast<std::size_t>((std::clamp)(
			cfg.maxDancers, 1, static_cast<int>(Settings::kMaxDancerSlots)));
		std::unordered_set<RE::Actor*> cast{ centerActor };
		stagePerformers.push_back(RE::NiPointer<RE::Actor>{ centerActor });
		const auto add = [&](RE::Actor* a_actor) {
			if (!a_actor || a_actor->IsDead() || a_actor->IsDisabled()) return;
			if (!cast.insert(a_actor).second) return;
			if (stagePerformers.size() >= limit) return;
			stagePerformers.push_back(RE::NiPointer<RE::Actor>{ a_actor });
		};
		for (const auto& handle : a_actors) add(handle.get());
		if (!npcMode && cfg.addPartners) {
			const auto followers = CollectFollowers();
			for (const auto& name : cfg.dancePartners) {
				for (const auto& handle : followers) {
					auto* f = handle.get();
					if (f && f->GetName() == name) add(f);
				}
			}
		}
		if (stagePerformers.size() > limit) stagePerformers.resize(limit);

		ResolveStageCell();
		const bool useStage = stageCell != nullptr;
		if (useStage) {
			cCenter = RE::NiPoint3{ 0.0f, 0.0f, kStageFloorZ };
			cYaw = 0.0f; // facing +Y, toward the audience
		} else {
			cCenter = centerActor->GetPosition();
			cYaw = centerActor->GetAngleZ(); // radians
		}

		// Capture everyone's pre-show state BEFORE moving anybody.
		for (const auto& handle : stagePerformers) CaptureBackupFor(handle);

		stageAnchors.clear();
		approachQueue.clear();
		if (useStage) {
			for (std::size_t i = 0; i < stagePerformers.size(); ++i) {
				auto* actor = stagePerformers[i].get();
				if (!actor) continue;
				RE::NiPoint3 pos = cCenter;
				float yaw = cYaw;
				if (i > 0) RingSlot(i - 1, pos, yaw);
				StageAnchor anchor;
				anchor.actor = stagePerformers[i];
				anchor.pos = pos;
				anchor.yaw = yaw;
				stageAnchors.push_back(anchor);
				const auto from = actor->GetPosition();
				auto* fromCell = actor->GetParentCell();
				TeleportToStage(actor, pos, yaw);
				spdlog::info("[VictoryEncore] stage entry: '{}' slot={} -> ({:.0f}, {:.0f}, {:.0f}) "
				             "yaw={:.0f}deg (from cell 0x{:08X} at ({:.0f}, {:.0f}, {:.0f}))",
					actor->GetName(), i, pos.x, pos.y, pos.z, yaw * 57.29578f,
					fromCell ? fromCell->GetFormID() : 0u, from.x, from.y, from.z);
			}
			stageAnchorTimer = kStageAnchorSeconds;
			stageLightingState = -1;
		} else {
			centerActor->SetPosition(cCenter, true);
			centerActor->SetRotationZ(cYaw);
			for (std::size_t i = 1; i < stagePerformers.size(); ++i) {
				auto* actor = stagePerformers[i].get();
				if (!actor) continue;
				RE::NiPoint3 target{};
				float targetYaw = 0.0f;
				RingSlot(i - 1, target, targetYaw);
				ApproachState st;
				st.actor = stagePerformers[i];
				st.startPos = actor->GetPosition();
				st.targetPos = target;
				st.startYaw = actor->GetAngleZ();
				st.targetYaw = targetYaw;
				st.delay = static_cast<float>(i - 1) * 0.16f;
				st.duration = 0.70f;
				approachQueue.push_back(std::move(st));
			}
		}
		spdlog::info("[VictoryEncore] stage cast built: count={} center='{}' at ({:.0f}, {:.0f}, {:.0f}) stage={}",
			stagePerformers.size(), centerActor->GetName(), cCenter.x, cCenter.y, cCenter.z,
			useStage ? "MMD Stage" : "fallback (current location)");
	}

	// Ring slot around C: first 6 companions at r=150, remaining up to 9 at
	// r=245. Angles and yaw are in radians.
	bool Showcase::RingSlot(std::size_t a_order, RE::NiPoint3& a_pos, float& a_yaw) const
	{
		constexpr float kPi = 3.14159265358979323846f;
		const float cYawDeg = cYaw * 180.0f / kPi;
		const int ring = static_cast<int>(a_order / kRingCapacity);
		const int slotInRing = static_cast<int>(a_order % kRingCapacity);
		const float radius = kRingInnerRadius + static_cast<float>(ring) * kRingStep;
		const float angleDeg = cYawDeg + 30.0f + static_cast<float>(ring) * 30.0f +
			static_cast<float>(slotInRing) * (360.0f / static_cast<float>(kRingCapacity));
		const float rad = angleDeg * kPi / 180.0f;
		a_pos = RE::NiPoint3{ cCenter.x + std::cos(rad) * radius,
			cCenter.y + std::sin(rad) * radius, cCenter.z };
		a_yaw = (angleDeg + 180.0f) * kPi / 180.0f;
		return true;
	}

	void Showcase::ResolveStageCell()
	{
		if (stageCell) return;
		auto* form = RE::TESForm::LookupByEditorID(kStageCellEditorID);
		if (form) stageCell = form->As<RE::TESObjectCELL>();
		if (!stageCell) {
			if (!stageResolved) {
				stageResolved = true;
				spdlog::warn("[VictoryEncore] MMD Stage cell '{}' not found (is mmdsteage.esp "
				             "enabled?); falling back to the current location",
					kStageCellEditorID);
			}
			return;
		}
		stageResolved = true;
		spdlog::info("[VictoryEncore] MMD Stage cell resolved: '{}' formID=0x{:08X} interior={} attached={}",
			kStageCellEditorID, stageCell->GetFormID(), stageCell->IsInteriorCell(),
			stageCell->IsAttached());
	}

	void Showcase::TeleportToStage(RE::Actor* a_actor, const RE::NiPoint3& a_pos, float a_yaw)
	{
		if (!a_actor || !stageCell) return;
		MoveRefTo(a_actor, stageCell, nullptr, a_pos, RE::NiPoint3{ 0.0f, 0.0f, a_yaw });
	}

	void Showcase::ApplyStageLighting(bool a_lit)
	{
		if (!stageCell) return;
		int decor = 0;
		int triggers = 0;
		int changed = 0;
		stageCell->ForEachReference([&](RE::TESObjectREFR& a_target) {
			auto* refr = &a_target;
			auto* base = refr->GetBaseObject();
			if (!base) return RE::BSContainer::ForEachResult::kContinue;
			// The mod's activator script toggles the stage lights on its own;
			// keep it disabled for the whole performance so it cannot fight
			// our intro-dark / main-lit control.
			if (IsStageTriggerBase(base)) {
				++triggers;
				if (!refr->IsDisabled()) {
					refr->Disable();
					++changed;
				}
				return RE::BSContainer::ForEachResult::kContinue;
			}
			if (!IsStageDecorBase(base)) return RE::BSContainer::ForEachResult::kContinue;
			++decor;
			if (a_lit) {
				EnableRef(refr);
			} else {
				if (!refr->IsDisabled()) ++changed;
				refr->Disable();
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
		spdlog::info("[VictoryEncore] stage lighting -> {} (decorRefs={} triggerRefs={} changed={})",
			a_lit ? "LIT" : "DARK", decor, triggers, changed);
	}

	// Applies the requested lighting once the stage cell is actually loaded
	// (the teleport loads it asynchronously) and de-duplicates per state.
	void Showcase::EnsureStageLighting(bool a_lit)
	{
		if (!stageCell) return;
		const int want = a_lit ? 1 : 0;
		if (stageLightingState == want) return;
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || player->GetParentCell() != stageCell) return;
		if (!stageCell->IsAttached()) return;
		ApplyStageLighting(a_lit);
		stageLightingState = want;
	}

	void Showcase::UpdateStageAnchors(float a_delta)
	{
		if (stageAnchors.empty()) return;
		if (stageAnchorTimer > 0.0f) stageAnchorTimer -= a_delta;
		const bool pin = stageAnchorTimer > 0.0f;
		if (!pin) {
			stageAnchors.clear();
			return;
		}
		for (const auto& anchor : stageAnchors) {
			auto* actor = anchor.actor.get();
			if (!actor || actor->IsDead()) continue;
			if (stageCell && actor->GetParentCell() != stageCell) continue;
			actor->SetPosition(anchor.pos, true);
			actor->SetRotationZ(anchor.yaw);
		}
	}

	void Showcase::UpdateFormationApproach(float a_delta)
	{
		if (approachQueue.empty()) return;
		for (auto& st : approachQueue) {
			if (st.done) continue;
			auto* actor = st.actor.get();
			if (!actor || actor->IsDead()) { st.done = true; continue; }
			st.elapsed += a_delta;
			if (st.elapsed < st.delay) continue;
			const float t = (std::clamp)((st.elapsed - st.delay) / st.duration, 0.0f, 1.0f);
			const float ease = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
			const RE::NiPoint3 pos = st.startPos + (st.targetPos - st.startPos) * ease;
			actor->SetPosition(pos, true);
			constexpr float kPi = 3.14159265358979323846f;
			float deltaYaw = st.targetYaw - st.startYaw;
			while (deltaYaw > kPi) deltaYaw -= 2.0f * kPi;
			while (deltaYaw < -kPi) deltaYaw += 2.0f * kPi;
			actor->SetRotationZ(st.startYaw + deltaYaw * ease);
			if (t >= 1.0f) st.done = true;
		}
	}

	// Mid-dance partner pull: configured dance partners that were not on
	// stage at showcase start are pulled onto the stage while the dance runs
	// (checked every 2 s), so a partner that lagged behind or arrived late
	// still joins the number.
	void Showcase::PullDancePartners()
	{
		if (npcMode || previewMode || phase != Phase::kDance) return;
		const auto& cfg = Settings::Get();
		if (!cfg.addPartners || cfg.dancePartners.empty()) return;
		const std::size_t limit = static_cast<std::size_t>((std::clamp)(
			cfg.maxDancers, 1, static_cast<int>(Settings::kMaxDancerSlots)));
		if (stagePerformers.size() >= limit) return;

		const auto followers = CollectFollowers();
		for (const auto& name : cfg.dancePartners) {
			for (const auto& handle : followers) {
				auto* f = handle.get();
				if (!f || f->IsDead() || f->IsDisabled()) continue;
				if (f->GetName() != name) continue;
				if (std::find(stagePerformers.begin(), stagePerformers.end(), handle) !=
					stagePerformers.end()) {
					continue;
				}
				if (stagePerformers.size() >= limit) return;

				// Append-only backup of the arrival's pre-show state so the
				// restore still returns everyone to their original spot.
				CaptureBackupFor(handle);
				stagePerformers.push_back(handle);
				ParticipantGuard::Get().Protect(stagePerformers);

				const std::size_t order = stagePerformers.size() - 2;
				if (stageCell) {
					RE::NiPoint3 target{};
					float targetYaw = 0.0f;
					RingSlot(order, target, targetYaw);
					StageAnchor anchor;
					anchor.actor = handle;
					anchor.pos = target;
					anchor.yaw = targetYaw;
					stageAnchors.push_back(anchor);
					stageAnchorTimer = (std::max)(stageAnchorTimer, 0.8f);
					TeleportToStage(f, target, targetYaw);
					spdlog::info("[VictoryEncore] dance partner '{}' pulled onto the stage "
					             "(slot {} at ({:.0f}, {:.0f}, {:.0f}))",
						f->GetName(), stagePerformers.size() - 1, target.x, target.y, target.z);
				} else {
					ApproachState st;
					st.actor = handle;
					st.startPos = f->GetPosition();
					RingSlot(order, st.targetPos, st.targetYaw);
					st.startYaw = f->GetAngleZ();
					st.delay = 0.0f;
					st.duration = 0.70f;
					approachQueue.push_back(std::move(st));
					spdlog::info("[VictoryEncore] dance partner '{}' pulled into the formation "
					             "(slot {})", f->GetName(), stagePerformers.size() - 1);
				}

				ApplyStageOptions();
				// A partner joining mid-dance must also dance: register her
				// graph character for the clock and join the OAR trigger.
				const void* ch = CharacterInstance(f);
				danceClockTargets.push_back({ handle, ch });
				DancePlayback::Get().AddPerformer(f, ch);
			}
		}
	}

	void Showcase::CaptureBackupFor(const RE::NiPointer<RE::Actor>& a_handle)
	{
		auto* actor = a_handle.get();
		if (!actor) return;
		for (const auto& existing : stageBackup) {
			if (existing.actor.get() == actor) return;
		}
		StageBackup b;
		b.actor = a_handle;
		b.position = actor->GetPosition();
		b.angle = actor->GetAngle();
		b.cell = actor->GetParentCell();
		b.world = actor->GetWorldspace();
		b.scene = actor->GetCurrentScene();
		b.combatTarget = actor->GetActorRuntimeData().currentCombatTarget;
		b.collision = actor->HasCollision();
		b.aiEnabled = actor->IsAIEnabled();
		if (auto* cc = actor->GetCharController()) {
			b.hasCharController = true;
			b.ccNoSim = cc->flags.any(RE::CHARACTER_FLAGS::kNoSim);
			b.ccNoCharacterCollisions = cc->flags.any(RE::CHARACTER_FLAGS::kNoCharacterCollisions);
			b.ccNotPushable = cc->flags.any(RE::CHARACTER_FLAGS::kNotPushablePermanent);
			b.ccGravity = cc->gravity;
		}
		stageBackup.push_back(b);
	}

	void Showcase::ClearStagePerformers()
	{
		ParticipantGuard::Get().Unprotect();
		approachQueue.clear();
		stageAnchors.clear();
		stageAnchorTimer = 0.0f;
		bool leftStage = false;
		for (const auto& backup : stageBackup) {
			auto* actor = backup.actor.get();
			if (!actor || actor->IsDead()) continue;
			// Return to the original place (and cell) first: MoveTo_Impl
			// reloads the original cell when the encore moved us to the stage.
			if (backup.cell && actor->GetParentCell() != backup.cell) {
				leftStage = true;
				spdlog::info("[VictoryEncore] stage exit: '{}' back to cell 0x{:08X} at "
				             "({:.0f}, {:.0f}, {:.0f})",
					actor->GetName(), backup.cell->GetFormID(),
					backup.position.x, backup.position.y, backup.position.z);
				MoveRefTo(actor, backup.cell, backup.world, backup.position, backup.angle);
			}
			actor->SetPosition(backup.position, true);
			actor->SetRotationZ(backup.angle.z);
			actor->SetCollision(backup.collision);
			actor->EnableAI(backup.aiEnabled);
			if (backup.hasCharController) {
				if (auto* cc = actor->GetCharController()) {
					if (backup.ccNoSim) cc->flags.set(RE::CHARACTER_FLAGS::kNoSim);
					else cc->flags.reset(RE::CHARACTER_FLAGS::kNoSim);
					if (backup.ccNoCharacterCollisions)
						cc->flags.set(RE::CHARACTER_FLAGS::kNoCharacterCollisions);
					else cc->flags.reset(RE::CHARACTER_FLAGS::kNoCharacterCollisions);
					if (backup.ccNotPushable)
						cc->flags.set(RE::CHARACTER_FLAGS::kNotPushablePermanent);
					else cc->flags.reset(RE::CHARACTER_FLAGS::kNotPushablePermanent);
					cc->gravity = backup.ccGravity;
				}
			}
			// Resume the scene that was interrupted by the dance (best effort:
			// the scene may have finished meanwhile, the engine ignores stale
			// scene pointers) and re-link the combat target so the fight the
			// dancer was pulled out of continues where it left off.
			if (backup.scene) {
				actor->SetCurrentScene(backup.scene);
				spdlog::info("[VictoryEncore] scene restored for '{}'", actor->GetName());
			}
			if (backup.combatTarget) {
				if (auto* target = backup.combatTarget.get().get(); target && !target->IsDead()) {
					actor->GetActorRuntimeData().currentCombatTarget = backup.combatTarget;
					spdlog::info("[VictoryEncore] combat resumed for '{}' -> '{}'",
						actor->GetName(), target->GetName());
				}
			}
		}
		stageBackup.clear();
		if (leftStage && stageCell && stageCell->IsAttached()) {
			// Leave the stage lit again for the next visitor.
			ApplyStageLighting(true);
		}
		// Force a fresh lighting pass on the next stage entry (the cell may
		// have been unloaded/reloaded meanwhile).
		stageLightingState = -1;
		for (const auto& handle : stagePerformers) {
			auto* actor = handle.get();
			if (actor && !actor->IsDead()) {
				actor->NotifyAnimationGraph(RE::BSFixedString(kDanceResetEvent));
				actor->ClearExpressionOverride();
			}
		}
		stagePerformers.clear();
	}

	void Showcase::CaptureStageBackup()
	{
		// Additive: actors already backed up (and possibly already moved to
		// the stage) keep their original pre-show snapshot.
		for (const auto& handle : stagePerformers) CaptureBackupFor(handle);
	}

	void Showcase::EnforceUnequip()
	{
		const auto& cfg = Settings::Get();
		if (!cfg.unequipWeapons && !cfg.unequipShield) return;
		for (const auto& handle : stagePerformers) {
			auto* actor = handle.get();
			if (!actor || actor->IsDead()) continue;
			int removed = 0;
			std::string failed;
			std::vector<RE::TESBoundObject*> handled;
			const auto tryUnequip = [&](RE::TESBoundObject* a_obj, RE::ExtraDataList* a_extra) {
				if (!a_obj) return;
				if (std::find(handled.begin(), handled.end(), a_obj) != handled.end()) return;
				handled.push_back(a_obj);
				if (UnequipSlot(actor, a_obj, a_extra)) {
					++removed;
				} else {
					if (!failed.empty()) failed += ", ";
					failed += a_obj->GetName();
				}
			};
			if (cfg.unequipWeapons) {
				for (const bool left : { false, true }) {
					auto* entry = actor->GetEquippedEntryData(left);
					if (entry && entry->object && entry->object->As<RE::TESObjectWEAP>()) {
						tryUnequip(entry->object, FirstExtra(entry));
					} else if (auto* obj = actor->GetEquippedObject(left)) {
						// Entry data can be missing for scripted / extra-data
						// weapons; fall back to the equipped object itself.
						if (auto* weap = obj->As<RE::TESObjectWEAP>()) tryUnequip(weap, nullptr);
					}
				}
				if (auto* ammo = actor->GetCurrentAmmo()) {
					tryUnequip(ammo, nullptr);
				}
			}
			if (cfg.unequipShield) {
				auto* entry = actor->GetEquippedEntryData(true);
				auto* leftObj = entry && entry->object ? entry->object : actor->GetEquippedObject(true);
				if (auto* arm = leftObj ? leftObj->As<RE::TESObjectARMO>() : nullptr) {
					if (arm->HasKeywordString("WeapTypeShield") ||
						arm->HasKeywordString("ArmorShield") ||
						arm->HasKeywordString("Shield")) {
						tryUnequip(arm, entry ? FirstExtra(entry) : nullptr);
					}
				}
			}
			if (removed > 0 || !failed.empty()) {
				spdlog::info("[VictoryEncore] showcase unequip: '{}' removed {} "
				             "(weapons={} shield={} failed={})", actor->GetName(), removed,
					cfg.unequipWeapons, cfg.unequipShield,
					failed.empty() ? "(none)" : failed.c_str());
			}
		}
	}

	void Showcase::ApplyStageOptions()
	{
		const auto& cfg = Settings::Get();
		if (stageBackup.empty()) CaptureStageBackup();
		for (const auto& handle : stagePerformers) {
			auto* actor = handle.get();
			if (!actor) continue;
			// Mandatory for the whole performance (restored on ClearStagePerformers):
			// drop combat/scene/AI, freeze physics so nothing can stagger,
			// knock back or push a dancer, and keep feet from clipping ground.
			if (actor->GetCurrentScene()) actor->SetCurrentScene(nullptr);
			if (actor->IsInCombat()) actor->StopCombat();
			actor->StopMoving(1.0f);
			// Put the weapon away (sheathe) regardless of the unequip toggle:
			// every dancer performs empty-handed.
			actor->DrawWeaponMagicHands(false);
			actor->SetCollision(false);
			if (auto* cc = actor->GetCharController()) {
				cc->flags.set(RE::CHARACTER_FLAGS::kNoSim,
					RE::CHARACTER_FLAGS::kNoCharacterCollisions,
					RE::CHARACTER_FLAGS::kNotPushablePermanent);
				cc->gravity = 0.0f;
			}
			actor->EnableAI(false);
		}
		EnforceUnequip();
		// Dancing hides every HUD movie (restored by RestoreCamera on Space).
		HUDGate::Get().SetAllHidden(true);
	}

	const void* Showcase::CharacterInstance(RE::Actor* a_actor) const
	{
		if (!a_actor) return nullptr;
		RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
		if (!a_actor->GetAnimationGraphManager(manager) || !manager) return nullptr;
		RE::BSSpinLockGuard lock(manager->GetRuntimeData().updateLock);
		for (auto& g : manager->graphs) {
			if (g && g->holder == a_actor &&
				(std::string_view(g->projectName.c_str()) == "DefaultFemale" ||
				 std::string_view(g->projectName.c_str()) == "DefaultMale")) {
				return &g->characterInstance;
			}
		}
		return nullptr;
	}

	// The animation graph pointer can change while the actor streams into the
	// stage cell; keep the per-dancer character pointer fresh so the OAR clip
	// clock keeps matching the dancer.
	void Showcase::RefreshDanceTargets()
	{
		for (auto& target : danceClockTargets) {
			auto* actor = target.actor.get();
			if (!actor) continue;
			if (const void* ch = CharacterInstance(actor); ch && ch != target.character) {
				target.character = ch;
			}
		}
	}

	void Showcase::BeginDanceStage()
	{
		if (!currentSong) return;
		LockControls();
		if (ActiveSongMode() == DanceMode::kGoroshi) {
			// Classic FNIS route: ldaNNN graph events drive the full authored
			// choreography from the working mod; no OAR session is involved.
			TriggerGoroshiDance();
			return;
		}
		std::vector<const void*> characters;
		danceClockTargets.clear();
		for (const auto& handle : stagePerformers) {
			if (auto* actor = handle.get(); actor && !actor->IsDead()) {
				if (const void* ch = CharacterInstance(actor)) {
					characters.push_back(ch);
					danceClockTargets.push_back({ handle, ch });
				}
			}
		}
		spdlog::info("[VictoryEncore] dance stage: song='{}' token={} submod='{}' "
		             "performers={} graphCharacters={} duration={:.2f}s",
			currentSong->title, currentSong->token, currentSong->oarSubmod,
			stagePerformers.size(), characters.size(), songDuration);
		++danceEpoch;
		LDAAnimationClock::Get().Start(danceEpoch, characters, currentSong->oarSubmod,
			songDuration);
		// Faction + song token + ClearConditionStateData + IdleForceDefaultState:
		// the DS_* OAR submod then replaces the vanilla standing idle with the
		// full authored choreography, on every dancer.
		DancePlayback::Get().Start(stagePerformers, currentSong->token);
		if (currentFacialTrack.Valid()) {
			LDAFacialController::Get().Start(&currentFacialTrack);
		} else {
			LDAFacialController::Get().Stop();
		}
	}

	void Showcase::LockControls()
	{
		if (controlsLocked) return;
		// LDA:R session input policy: gate the PlayerControls sink, never
		// touch ControlMap (mutating it mid-dispatch crashes other sinks).
		auto& gate = SessionInputGate::Get();
		if (!gate.Install()) return;
		gate.SetOwned(true);
		controlsLocked = true;
		// Showcase camera: locked to the song's authored camera track around
		// the lead dancer (orbit fallback). No manual camera or gameplay input.
		RE::Actor* centerActor = stagePerformers.empty() ? nullptr : stagePerformers.front().get();
		if (!centerActor) centerActor = RE::PlayerCharacter::GetSingleton();
		LDACameraController::Get().Start(centerActor, &currentCameraTrack);
		// Camera anti-penetration: the shot is pushed out of every
		// performer's body capsule (lead dancer included).
		LDACameraController::Get().SetBodyActors(stagePerformers);
		spdlog::info("[VictoryEncore] player input gated for showcase (preset camera={}, "
		             "camera locked to dancer, Space ends)", currentCameraTrack.Valid());
	}

	void Showcase::UnlockControls()
	{
		if (!controlsLocked) return;
		SessionInputGate::Get().SetOwned(false);
		controlsLocked = false;
		spdlog::info("[VictoryEncore] player input restored");
	}

	void Showcase::TriggerGoroshiDance()
	{
		if (!currentGoroshi) return;
		for (std::size_t i = 0; i < stagePerformers.size(); ++i) {
			auto* actor = stagePerformers[i].get();
			if (!actor || actor->IsDead()) continue;
			const auto ev = GoroshiCatalog::Get().EventFor(*currentGoroshi, i);
			if (ev.empty()) continue;
			actor->NotifyAnimationGraph(RE::BSFixedString(ev.c_str()));
		}
	}

	float Showcase::MusicPosition() const noexcept
	{
		return ActiveSongMode() == DanceMode::kGoroshi
			? GoroshiAudio::Get().Position()
			: LDAAudio::Get().Position();
	}

	bool Showcase::MusicPlaying() const noexcept
	{
		return ActiveSongMode() == DanceMode::kGoroshi
			? GoroshiAudio::Get().IsPlaying()
			: LDAAudio::Get().IsPlaying();
	}

	void Showcase::StopMusic()
	{
		GoroshiAudio::Get().Stop();
		LDAAudio::Get().Stop();
	}

	void Showcase::ClearDance()
	{
		if (ActiveSongMode() != DanceMode::kGoroshi) {
			DancePlayback::Get().Stop();
			LDAAnimationClock::Get().Stop();
		}
		danceClockTargets.clear();
		LDAFacialController::Get().Stop();
		SMFMenu::SetNowPlaying(nullptr);
		UnlockControls();
		for (const auto& handle : stagePerformers) {
			if (auto* actor = handle.get(); actor && !actor->IsDead()) {
				actor->NotifyAnimationGraph(RE::BSFixedString(kDanceResetEvent));
				actor->ClearExpressionOverride();
			}
		}
	}

	void Showcase::TriggerSegment(std::size_t a_index)
	{
		if (a_index >= plan.size()) return;
		const auto& item = plan[a_index];
		// Replay content = the winner's own kill animation: the entry's
		// performer is the enabled winner (player or NPC) who made the kill,
		// even when that winner also stands at C as a dancer.
		RE::Actor* target = nullptr;
		if (auto* p = item.performer.get(); p && !p->IsDead()) target = p;
		if (!target) {
			if (auto* h = item.holder.get(); h && !h->IsDead()) target = h;
		}
		if (!target && !npcMode && Settings::Get().useCorpseTarget) {
			if (auto* v = lastVictim.get(); v && !v->IsDead()) target = v;
		}
		if (!target) target = winner.get();
		if (!target) {
			spdlog::debug("[VictoryEncore] replay segment {}/{} skipped: no live winner",
				a_index + 1, plan.size());
			return;
		}
		// Plays in the current view: the camera stays where it is (no
		// follow/refocus), the winner plays their killing animation.
		target->NotifyAnimationGraph(RE::BSFixedString(item.event.c_str()));
		spdlog::info("[VictoryEncore] intro replay segment {}/{} at {:.2f}s: {}{} on killer '{}'{}",
			a_index + 1, plan.size(), musicTimer,
			item.kill ? "[kill] " : item.finisher ? "[finisher] " : "[attack] ",
			item.event, target->GetName(),
			item.victim.get() ? item.victim.get()->GetName() : "");
	}

	void Showcase::StartFadeOut()
	{
		phase = Phase::kFadeOut;
		phaseTime = 0.0f;
		StopMusic();
		ClearDance();
		ClearStagePerformers();
		RestoreCamera();
		spdlog::info("[VictoryEncore] showcase finished (npcMode={})", npcMode);
		winner.reset();
		npcMode = false;
	}

	void Showcase::Abort()
	{
		StopMusic();
		ClearDance();
		ClearStagePerformers();
		RestoreCamera();
		phase = Phase::kIdle;
		plan.clear();
		segmentTimes.clear();
		planIndex = 0;
		winner.reset();
		npcMode = false;
		// Clear pending encounter state so the next battle can arm cleanly.
		victoryArmed = false;
		processedDeaths.clear();
		roster.clear();
		playerEngaged = false;
		engagedFollowers.clear();
		engagedAllies.clear();
		killCount = 0;
		lastPartyKillTime = -100.0f;
	}

	void Showcase::RestoreCamera()
	{
		LDACameraController::Get().Stop();
		HUDGate::Get().Restore();
	}

	// The only manual action during a performance is Space to end it.
	// Everything else (mouse, WASD, LMB/RMB, volume keys, camera control)
	// is disabled: the dance is the actor's sole idle state and cannot be
	// interrupted until Space is pressed.
	void Showcase::HandleSceneHotkeys(float a_delta)
	{
		const bool sceneActive = phase != Phase::kIdle || previewMode;
		if (!sceneActive || SMFMenu::IsMainMenuOpen()) {
			spaceWasDown = false;
			return;
		}
		const bool space = Platform::IsKeyDown(VK_SPACE);
		if (space && !spaceWasDown) {
			spdlog::info("[VictoryEncore] Space pressed: ending scene");
			if (previewMode) StopPreview();
			else StartFadeOut();
		}
		spaceWasDown = space;
	}

	void Showcase::UpdateIntro(float a_delta)
	{
		phaseTime += a_delta;
		// Master clock = audio position; falls back to frame time once the
		// audio stops advancing so the intro can never stall.
		const float pos = MusicPosition();
		if (pos > lastMusicPos + 0.0005f) musicTimer = pos;
		else musicTimer += a_delta;
		lastMusicPos = pos;

		// Intro = dark stage: all stage lights / audience / FX are switched
		// off as soon as the stage cell is loaded.
		EnsureStageLighting(false);

		// The dance runs from the first beat of the intro; the kill replays
		// fire on top of it.
		if (ActiveSongMode() == DanceMode::kLdaR) {
			targetRefreshTimer += a_delta;
			if (targetRefreshTimer >= 0.5f) {
				targetRefreshTimer = 0.0f;
				RefreshDanceTargets();
			}
			LDAAnimationClock::Get().SetSeconds(musicTimer);
			DancePlayback::Get().Update(a_delta, danceClockTargets, true);
		}

		// Showcase camera: locked to the song track around the dancer.
		LDACameraController::Get().Update(a_delta, musicTimer);

		// Strictly inside [0, introEnd): fire every scheduled enemy-kill
		// replay whose start time has been reached.
		if (segmentTimes.size() == plan.size()) {
			while (planIndex < plan.size() && musicTimer >= segmentTimes[planIndex]) {
				// Let the showcase-start stage transition (teleport/unequip)
				// settle before the first replay event fires.
				if (planIndex == 0 && musicTimer < 0.35f) break;
				TriggerSegment(planIndex);
				++planIndex;
			}
		}

		unequipCheckTimer += a_delta;
		if (unequipCheckTimer >= 1.0f) {
			unequipCheckTimer = 0.0f;
			EnforceUnequip();
		}
		if (ActiveSongMode() == DanceMode::kLdaR) {
			for (const auto& handle : stagePerformers) {
				if (auto* actor = handle.get(); actor && !actor->IsDead()) {
					LDAFacialController::Get().Update(musicTimer, actor);
				}
			}
		}
		if (musicTimer >= introEnd) EndIntro();
	}

	void Showcase::EndIntro()
	{
		spdlog::info("[VictoryEncore] INTRO -> MAIN SONG at {:.2f}s (window was [0.00,{:.2f})s): "
		             "enemy kill replay off, starting dance", musicTimer, introEnd);
		phase = Phase::kDance;
		phaseTime = 0.0f;
		plan.clear();
		segmentTimes.clear();
		planIndex = 0;
		// Main song: lights back on, dancers lit by the stage lights. The
		// dance is already running since the first beat of the intro, so the
		// choreography stays in sync with the song clock.
		ApplyStageOptions();
		EnsureStageLighting(true);
	}

	void Showcase::UpdateDance(float a_delta)
	{
		phaseTime += a_delta;
		// The music position is the master clock while the track is playing.
		// A custom track can be shorter than the dance package's song; once
		// the audio stops advancing, keep the choreography running on frame
		// time instead of freezing it at the audio's last position.
		const float pos = MusicPosition();
		if (pos > lastMusicPos + 0.0005f) {
			musicTimer = pos;
		} else {
			musicTimer += a_delta;
		}
		lastMusicPos = pos;
		EnsureStageLighting(true);
		if (ActiveSongMode() == DanceMode::kLdaR) {
			targetRefreshTimer += a_delta;
			if (targetRefreshTimer >= 0.5f) {
				targetRefreshTimer = 0.0f;
				RefreshDanceTargets();
			}
			LDAAnimationClock::Get().SetSeconds(musicTimer);
			DancePlayback::Get().Update(a_delta, danceClockTargets, true);
		}
		// Auto-pull: every 2 s while dancing, configured dance partners that
		// are not yet on stage are pulled into the formation ring.
		partnerPullTimer += a_delta;
		if (partnerPullTimer >= 2.0f) {
			partnerPullTimer = 0.0f;
			PullDancePartners();
		}
		// Re-assert the weapon/arrow/shield unequip during the dance: scripts
		// or the dance graph can re-equip an item mid-show and interrupt the
		// choreography. No-op (and no log) once everything is off.
		unequipCheckTimer += a_delta;
		if (unequipCheckTimer >= 1.0f) {
			unequipCheckTimer = 0.0f;
			EnforceUnequip();
		}
		LDACameraController::Get().Update(a_delta, musicTimer);
		if (ActiveSongMode() == DanceMode::kLdaR) {
			for (const auto& handle : stagePerformers) {
				if (auto* actor = handle.get(); actor && !actor->IsDead()) {
					LDAFacialController::Get().Update(musicTimer, actor);
				}
			}
		}
		// No automatic end: the dance loops until Space ends the scene.
		// Loop the master clock so OAR clip time, facial animation and the
		// authored camera track stay in sync and never freeze at song end.
		if (songDuration > 1.0f && musicTimer >= songDuration) {
			musicTimer = std::fmod(musicTimer, songDuration);
		}
	}

	void Showcase::TickPhase(float a_delta, RE::Actor*)
	{
		switch (phase) {
		case Phase::kIntro:
			UpdateIntro(a_delta);
			break;
		case Phase::kDance:
			UpdateDance(a_delta);
			break;
		case Phase::kFadeOut:
			phaseTime += a_delta;
			if (phaseTime >= 0.5f) phase = Phase::kIdle;
			break;
		case Phase::kIdle:
			break;
		}
	}

	void Showcase::PreviewSong(int a_token)
	{
		if (previewMode && previewToken == a_token) {
			StopPreview();
			return;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || player->IsDead()) return;
		if (previewMode) StopPreview();
		if (phase != Phase::kIdle) return;
		ResolveForms();
		const GoroshiSong* gs = nullptr;
		const auto it = std::find_if(songView.begin(), songView.end(),
			[&](const LDASong& v) { return v.token == a_token; });
		if (it == songView.end()) {
			spdlog::warn("[VictoryEncore] preview song token {} not found", a_token);
			return;
		}
		const LDASong* song = &*it;
		currentFacialTrack = FacialTrack{};
		currentCameraTrack = CameraTrack{};
		if (song->classic) {
			gs = GoroshiCatalog::Get().ByToken(a_token);
			if (!gs || !GoroshiAudio::Get().Load(*gs)) return;
		} else {
			if (!LDAAudio::Get().Load(LDACatalog::Get().MusicPath(*song))) return;
			currentFacialTrack = LDACatalog::Get().LoadFacial(*song);
			currentCameraTrack = LDACatalog::Get().LoadCamera(*song);
		}
		previewMode = true;
		previewToken = a_token;
		currentSong = song;
		currentGoroshi = gs;
		songDuration = song->duration;
		lastDanceToken = a_token;
		// Preview is purely for watching the dance: no intro kill replay,
		// no montage plan; music and dance start together and run through.
		plan.clear();
		segmentTimes.clear();
		planIndex = 0;
		introEnd = 0.0f;
		winner = RE::NiPointer<RE::Actor>{ player };
		AddStagePerformers({ RE::NiPointer<RE::Actor>{ player } });
		CaptureStageBackup();
		ParticipantGuard::Get().Protect(stagePerformers);
		ApplyStageOptions();
		BeginDanceStage();
		const bool playing = song->classic
			? GoroshiAudio::Get().Play(Settings::Get().VolumeRatio())
			: LDAAudio::Get().Play(Settings::Get().VolumeRatio());
		if (!playing) {
			StopPreview();
			return;
		}
		phase = Phase::kDance;
		phaseTime = 0.0f;
		musicTimer = 0.0f;
		lastMusicPos = 0.0f;
		SMFMenu::SetNowPlaying(song->title.c_str());
		spdlog::info("[VictoryEncore] SONG PREVIEW: '{}' token={} mode={} duration={:.2f}s cameraTrack={}",
			song->title, song->token,
			song->classic ? "FNIS" : "LDA:R", song->duration, currentCameraTrack.Valid());
	}

	void Showcase::StopPreview()
	{
		if (!previewMode) return;
		previewMode = false;
		previewToken = 0;
		plan.clear();
		segmentTimes.clear();
		planIndex = 0;
		StopMusic();
		ClearDance();
		ClearStagePerformers();
		RestoreCamera();
		phase = Phase::kIdle;
		winner.reset();
		spdlog::info("[VictoryEncore] song preview stopped");
	}

	namespace
	{
		std::atomic<long long> g_lastActorTickMs{ 0 };
		std::uint64_t g_lastFrameSerial{ 0 };

		long long NowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::steady_clock::now().time_since_epoch()).count();
		}
	}

	void Showcase::OnFrame(float a_delta)
	{
		const auto now = NowMs();
		// Coalesce drivers by frame serial: MainPump bumps once per frame and
		// Actor::Update may fire inside the same frame - advance the clock
		// only once per frame (whichever driver arrives first wins).
		const auto serial = MainPump::FrameSerial();
		if (serial != 0 && serial == g_lastFrameSerial) {
			return;
		}
		g_lastFrameSerial = serial;
		const auto last = g_lastActorTickMs.exchange(now, std::memory_order_acq_rel);
		// Self-computed delta: the MainPump thunk carries no delta argument,
		// and switching drivers must not accumulate time twice per frame.
		if (last != 0) {
			a_delta = std::clamp(static_cast<float>(now - last) / 1000.0f, 0.0f, 0.1f);
		}

		// Refill the waveOut streaming buffers (4 x 0.2 s); without this the
		// showcase music goes silent after ~0.8 s.
		LDAAudio::Get().Update();

		// Selecting a dance in SMF auto-closes its main menu on the next
		// update tick. Preview mutations (unequip, animation graph, camera)
		// must never overlap an open ImGui menu: the equipment/attach events
		// can re-enter hdtSMP64's TBB frame sync and throw a std::system_error
		// deadlock, and menu close re-asserts the camera and makes it twitch.
		const bool justClosedMenu = SMFMenu::CloseMainMenuIfRequested();
		const bool menuOpen = SMFMenu::IsMainMenuOpen();
		const bool performanceActive = phase != Phase::kIdle || previewMode;

		// Preview requests also switch songs while a preview is running;
		// defer them until the menu is closed and no victory show is active.
		if (!menuOpen && !justClosedMenu && phase == Phase::kIdle) {
			const int request = pendingPreviewRequest.exchange(0, std::memory_order_acq_rel);
			if (request != 0) {
				if (previewMode) StopPreview();
				if (request > 0) PreviewSong(request);
			}
		}

		if (performanceActive) {
			if (!menuOpen) pendingPreviewRequest.store(0, std::memory_order_release);
			ParticipantGuard::Get().Enforce();
		}

		clock += a_delta;
		HandleSceneHotkeys(a_delta);
		UpdateFormationApproach(a_delta);
		UpdateStageAnchors(a_delta);

		// Liveness heartbeat: one line every 2 s while a show/preview runs.
		// If these stop appearing, the main-thread tick path died.
		if ((previewMode || phase != Phase::kIdle) && clock - lastHeartbeat >= 2.0f) {
			lastHeartbeat = clock;
			spdlog::info("[VictoryEncore] show tick: phase={} preview={} music={:.1f}/{:.1f}s "
			             "clocked={} clockChars={} clockActive={}",
				static_cast<int>(phase), previewMode, musicTimer, songDuration,
				LDAAnimationClock::Get().ClockedCount(),
				LDAAnimationClock::Get().ClockedCharacters().size(),
				LDAAnimationClock::Get().Active());
		}

		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) return;
		// Once a show starts, neither death nor newly arriving hostiles can
		// cancel it: participants are invulnerable and the dance runs until
		// Space ends the scene.
		if (previewMode) {
			if (phase == Phase::kDance) UpdateDance(a_delta);
			return;
		}
		if (phase != Phase::kIdle) {
			TickPhase(a_delta, player);
			return;
		}
		if (player->IsDead()) return;

		const auto& cfg = Settings::Get();
		if (!cfg.playerVictory && !cfg.followerVictory && !cfg.npcVictory) return;

		// Attack/kill animation capture sinks: attach lazily now that the
		// player and its animation graph really exist (at plugin load the
		// player singleton is not available yet).
		EnsureSink(player);
		const auto followers = CollectFollowers();
		bool followerInCombat = false;
		for (const auto& handle : followers) {
			if (auto* f = handle.get(); f && f->IsInCombat()) {
				followerInCombat = true;
				break;
			}
		}

		// Any hostile actor near the player fighting the player's party arms
		// the victory check, including allied-NPC vs enemy engagements.
		auto* processLists = RE::ProcessLists::GetSingleton();
		std::vector<RE::Actor*> nearby{};
		const float sqRadius = cfg.enemySearchRadius * cfg.enemySearchRadius;
		const auto origin = player->GetPosition();
		if (processLists) {
			nearby.reserve(96);
			for (auto& handle : processLists->highActorHandles) {
				auto* actor = handle.get().get();
				if (!actor || actor == player || actor->IsDead() || actor->IsDisabled()) continue;
				if (actor->GetPosition().GetSquaredDistance(origin) > sqRadius) continue;
				nearby.push_back(actor);
			}
		}

		const auto hostileToParty = [&](RE::Actor* a_actor) {
			if (!a_actor) return false;
			if (a_actor->IsHostileToActor(player)) return true;
			for (const auto& handle : followers) {
				if (auto* f = const_cast<RE::Actor*>(handle.get()); f && a_actor->IsHostileToActor(f)) {
					return true;
				}
			}
			return false;
		};

		// Skyrim's IsInCombat() flag lingers on the player/followers long after
		// the last enemy dies. Arm and settle victory from live combat targets
		// on either side, never from the raw lingering flag alone.
		const auto targetsParty = [&](RE::Actor* a_actor) {
			if (!a_actor) return false;
			auto* target = a_actor->GetActorRuntimeData().currentCombatTarget.get().get();
			if (!target || target->IsDead()) return false;
			return target == player || target->IsPlayerTeammate() ||
				engagedAllies.contains(target);
		};
		const auto partyTargetsHostile = [&](RE::Actor* a_member) {
			if (!a_member) return false;
			auto* target = a_member->GetActorRuntimeData().currentCombatTarget.get().get();
			return target && !target->IsDead() && hostileToParty(target);
		};

		std::vector<RE::Actor*> activeHostiles{};
		bool npcPartyInCombat = false;
		for (auto* actor : nearby) {
			if (!actor->IsInCombat() || !hostileToParty(actor)) continue;
			activeHostiles.push_back(actor);
			const auto targetHandle = actor->GetActorRuntimeData().currentCombatTarget;
			if (auto* target = targetHandle.get().get()) {
				if (target != player && !target->IsPlayerTeammate() &&
					!target->IsHostileToActor(player) && !target->IsDead()) {
					lastAllyCombatant = RE::NiPointer<RE::Actor>{ target };
					engagedAllies.insert(target);
					EnsureSink(target);
					npcPartyInCombat = true;
				}
			}
		}

		bool activeEngagement = false;
		for (auto* actor : activeHostiles) {
			if (targetsParty(actor)) { activeEngagement = true; break; }
		}
		if (!activeEngagement && (partyTargetsHostile(player) || followerInCombat)) {
			if (partyTargetsHostile(player)) activeEngagement = true;
			for (const auto& handle : followers) {
				if (auto* f = handle.get(); f && partyTargetsHostile(f)) {
					activeEngagement = true;
					break;
				}
			}
		}

		const bool playerInCombat = player->IsInCombat();
		const bool partyInCombat = activeEngagement ||
			(cfg.npcVictory && npcPartyInCombat) ||
			(playerInCombat && !activeHostiles.empty() && !victoryArmed);

		if (partyInCombat) {
			if (victoryArmed && clock - lastVictoryBlockLog >= 5.0f) {
				lastVictoryBlockLog = clock;
				spdlog::info("[VictoryEncore] victory holding: party still in combat "
				             "(activeHostiles={} npcPartyInCombat={} kills={})",
					activeHostiles.size(), npcPartyInCombat, killCount);
			}
			if (!victoryArmed) {
				BeginEncounter(player);
				victoryArmed = true;
			}
			combatEndTimer = 0.0f;
			// Remember everyone currently fighting on the party's side; all
			// of them are winners once the encounter clears.
			if (playerInCombat || partyTargetsHostile(player)) playerEngaged = true;
			for (const auto& handle : followers) {
				if (auto* f = handle.get(); f && (f->IsInCombat() || partyTargetsHostile(f)) &&
					f->IsPlayerTeammate()) {
					engagedFollowers.insert(f);
					// Followers can win the encore too: capture their attack /
					// killmove events so their kill animation can be replayed.
					EnsureSink(f);
				}
			}
		} else if (victoryArmed) {
			TrackDeaths(player);
			combatEndTimer += a_delta;
			// Only previously engaged hostiles still targeting the party can
			// hold back the settlement; fleeing/disengaged enemies must not.
			bool engagedAlive = false;
			for (const auto& handle : roster) {
				if (auto* actor = handle.get(); actor && !actor->IsDead()) {
					if (actor->IsInCombat() && hostileToParty(actor) && targetsParty(actor)) {
						engagedAlive = true;
						break;
					}
				}
			}
			const bool activeHostileNear = HasActiveHostile(player, 4000.0f);
			const bool cleared = !engagedAlive && !activeHostileNear;
			// Victory requires a real fight: a big hostile group (>=
			// victoryMinEnemies engaged at peak) or the defeat of a powerful
			// unit (level >= player+gap, e.g. a solo boss). Routine 1-3
			// enemy skirmishes settle silently without an encore.
			const bool bigFight = rosterPeak >= cfg.victoryMinEnemies;
			const bool won = killedStrongEnemy ||
				(bigFight && (killCount >= cfg.minKills ||
				              (clock - lastPartyKillTime) <= 2.0f));
			if (combatEndTimer >= cfg.victoryDelay && clock - lastVictoryBlockLog >= 3.0f) {
				lastVictoryBlockLog = clock;
				spdlog::info("[VictoryEncore] victory pending: cleared={} won={} kills={} (min {}) "
				             "enemiesPeak={} strong={} engagedAlive={} activeHostile={} timer={:.1f}s",
					cleared, won, killCount, cfg.minKills, rosterPeak, killedStrongEnemy,
					engagedAlive, activeHostileNear, combatEndTimer);
			}
			if (cleared && won && combatEndTimer >= cfg.victoryDelay) {
				victoryArmed = false;
				roster.clear();
				const auto clearEngagement = [&]() {
					playerEngaged = false;
					engagedFollowers.clear();
					engagedAllies.clear();
				};
				// The random-dance encore itself is optional (settings page).
				if (!cfg.randomDanceOnVictory) {
					clearEngagement();
					return;
				}
				// Every winner joins the encore: the player, party followers
				// and allied NPCs that fought the encounter, deduplicated and
				// capped by the dancer limit.
				std::vector<RE::Actor*> winners;
				std::unordered_set<RE::Actor*> seen;
				const auto consider = [&](RE::Actor* a_actor) {
					if (a_actor && !a_actor->IsDead() && !a_actor->IsDisabled() &&
						seen.insert(a_actor).second) {
						winners.push_back(a_actor);
					}
				};
				if (cfg.playerVictory && playerEngaged) consider(player);
				if (cfg.followerVictory) {
					for (auto* f : engagedFollowers) consider(f);
				}
				if (cfg.npcVictory) {
					for (auto* a : engagedAllies) {
						if (a != player && !a->IsPlayerTeammate() && IsHumanoid(a)) consider(a);
					}
				}
				if (winners.empty() && cfg.playerVictory && !player->IsDead()) {
					consider(player);
				}
				while (winners.size() > static_cast<std::size_t>(cfg.maxDancers)) {
					winners.pop_back();
				}
				clearEngagement();
				if (!winners.empty()) {
					StartShowcaseGroup(winners, winners.front() != player);
				}
			} else if (combatEndTimer > 15.0f) {
				victoryArmed = false;
				roster.clear();
				playerEngaged = false;
				engagedFollowers.clear();
				engagedAllies.clear();
			}
		}
	}
}
