#include "PCH.h"

#include "Showcase.h"
#include "LDAAudio.h"
#include "LDACamera.h"
#include "LDAFacial.h"
#include "MusicAnalyzer.h"
#include "Platform.h"
#include "ReplayPlanner.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <string>

namespace
{
	using namespace VE;

	constexpr const char* kKillmoveTable = "Data\\SKSE\\Plugins\\VictoryEncore\\killmoves.txt";
	constexpr const char* kKillmoveTableAlt = "..\\Data\\SKSE\\Plugins\\VictoryEncore\\killmoves.txt";
	constexpr const char* kDanceStudioPlugin = "DanceStudioData.esl";
	constexpr RE::FormID kDanceTokenForm = 0x800;    // DanceStudioSelectedSong (GLOB)
	constexpr RE::FormID kParticipantsForm = 0x802;  // DanceStudioParticipants (FACT)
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
}

namespace VE
{
	class AnimEventSink final : public RE::BSTEventSink<RE::BSAnimationGraphEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::BSAnimationGraphEvent* a_event,
			RE::BSTEventSource<RE::BSAnimationGraphEvent>*) override
		{
			if (a_event && a_event->holder) {
				auto* ref = const_cast<RE::TESObjectREFR*>(a_event->holder);
				auto* actor = ref->As<RE::Actor>();
				if (actor) {
					Showcase::Get().RecordAction(a_event->tag.c_str(), actor);
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	class DeathEventSink final : public RE::BSTEventSink<RE::TESDeathEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::TESDeathEvent* a_event,
			RE::BSTEventSource<RE::TESDeathEvent>*) override
		{
			if (a_event && a_event->dead && a_event->actorKiller.get()) {
				auto* killer = a_event->actorKiller.get()->As<RE::Actor>();
				auto* player = RE::PlayerCharacter::GetSingleton();
				Showcase& sc = Showcase::Get();
				if (a_event->actorDying.get() == player && killer && killer != player &&
					Settings::Get().npcVictory) {
					sc.StartNPCShowcase(killer);
				} else if (killer && killer != player && killer->IsPlayerTeammate() &&
					Settings::Get().followerVictory) {
					sc.NotifyFollowerKill(killer);
				}
			}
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
		return LDACatalog::Get().Entries();
	}

	void Showcase::LoadKillmoveTable()
	{
		knownKillmoves.clear();
		std::ifstream f(kKillmoveTable);
		if (!f.is_open()) {
			f.open(kKillmoveTableAlt);
		}
		std::string line;
		while (std::getline(f, line)) {
			if (!line.empty() && line.back() == '\r') line.pop_back();
			if (!line.empty()) knownKillmoves.insert(Lower(line));
		}
		spdlog::info("[VictoryEncore] killmove event table: {} entries", knownKillmoves.size());
	}

	void Showcase::ResolveForms()
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		danceTokenGlobal = dh ? dh->LookupForm<RE::TESGlobal>(kDanceTokenForm, kDanceStudioPlugin) : nullptr;
		stagePerformerFaction = dh ? dh->LookupForm<RE::TESFaction>(kParticipantsForm, kDanceStudioPlugin) : nullptr;
		if (!danceTokenGlobal) {
			danceTokenGlobal = RE::TESForm::LookupByEditorID<RE::TESGlobal>("DanceStudioSelectedSong");
		}
		if (!stagePerformerFaction) {
			stagePerformerFaction = RE::TESForm::LookupByEditorID<RE::TESFaction>("DanceStudioParticipants");
		}
		currentFollowerFaction = RE::TESForm::LookupByEditorID<RE::TESFaction>("CurrentFollowerFaction");
		humanoidKeyword = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("ActorTypeHumanoid");

		if (!sink) {
			sink = new AnimEventSink();
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				player->AddAnimationGraphEventSink(sink);
			}
		}
		if (!deathSink) {
			deathSink = new DeathEventSink();
			if (auto* es = RE::ScriptEventSourceHolder::GetSingleton()) {
				es->AddEventSink<RE::TESDeathEvent>(deathSink);
			}
		}
		spdlog::info("[VictoryEncore] forms: danceGlobal={} participants={} followerFaction={}",
			danceTokenGlobal != nullptr, stagePerformerFaction != nullptr,
			currentFollowerFaction != nullptr);
	}

	void Showcase::Initialize()
	{
		Settings::Get().Load();
		LoadKillmoveTable();
		LDACatalog::Get().Load(Settings::Get().ldaRoot);
		ResolveForms();
	}

	void Showcase::OnSettingsChanged()
	{
		ResolveForms();
		const auto& cfg = Settings::Get();
		LDAAudio::Get().SetVolume(cfg.musicVolume);
		LDACatalog::Get().Load(cfg.ldaRoot);
		spdlog::info("[VictoryEncore] settings applied: player={} follower={} npc={} volume={:.2f}",
			cfg.playerVictory, cfg.followerVictory, cfg.npcVictory, cfg.musicVolume);
	}

	void Showcase::Reset()
	{
		Abort();
		StopPreview();
		wasInCombat = false;
		followerWasInCombat = false;
		victoryArmed = false;
		followerVictoryArmed = false;
		combatEndTimer = 0.0f;
		followerCombatEndTimer = 0.0f;
		roster.clear();
		captured.clear();
		lastVictim.reset();
		lastFollowerKiller.reset();
		killCount = 0;
		followerKillCount = 0;
		plan.clear();
		segmentTimes.clear();
		planIndex = 0;
		lastDanceToken = 0;
		introCache.clear();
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
		static const char* kPrefixes[] = {
			"attackstart", "attackhit", "attackrelease", "attackpowerstart",
			"attackpowerrelease", "attackspinstart", "attackspinrelease",
			"bowrelease", "bowdrawrelease", "castspell", "spellcast",
			"weaponswing", "meleeattack", "unarmedattack", "dualwield"
		};
		for (const char* p : kPrefixes) {
			if (StartsWith(low, p)) return true;
		}
		return false;
	}

	bool Showcase::ShouldCaptureFrom(RE::Actor* a_actor) const
	{
		if (!a_actor) return false;
		const auto& cfg = Settings::Get();
		if (a_actor == RE::PlayerCharacter::GetSingleton()) return cfg.playerVictory;
		if (cfg.followerVictory && a_actor->IsPlayerTeammate()) return true;
		for (const auto& handle : roster) {
			if (handle.get() == a_actor) return true;
		}
		return false;
	}

	void Showcase::RecordAction(const char* a_event, RE::Actor* a_performer)
	{
		if (!a_event || !*a_event || !a_performer || phase != Phase::kIdle || previewMode) return;
		const auto& cfg = Settings::Get();
		if (!cfg.playerVictory && !cfg.followerVictory && !cfg.npcVictory) return;
		const bool finisher = IsKillmoveEvent(a_event);
		const bool attack = !finisher && IsNormalAttackEvent(a_event);
		if (!finisher && !attack) return;
		if (!ShouldCaptureFrom(a_performer)) return;
		const std::string name(a_event);
		if (!captured.empty() && captured.back().event == name &&
			captured.back().performer.get() == a_performer) {
			return;
		}
		CapturedAction item;
		item.event = name;
		item.finisher = finisher;
		item.timestamp = clock;
		item.holder = RE::NiPointer<RE::Actor>{ a_performer };
		RE::Actor* attacker = a_performer;
		if (finisher && a_performer->IsDead()) {
			if (auto* killer = a_performer->GetKiller()) attacker = killer;
		}
		item.performer = RE::NiPointer<RE::Actor>{ attacker };
		if (captured.size() >= kMaxCaptured) captured.erase(captured.begin());
		captured.push_back(std::move(item));
		if (a_performer->IsPlayerTeammate()) {
			lastFollowerKiller = RE::NiPointer<RE::Actor>{ a_performer };
		}
		spdlog::debug("[VictoryEncore] captured {}: {} ({})",
			finisher ? "finisher" : "attack", name, a_performer->GetName());
	}

	void Showcase::NotifyFollowerKill(RE::Actor* a_follower)
	{
		if (!a_follower || phase != Phase::kIdle) return;
		lastFollowerKiller = RE::NiPointer<RE::Actor>{ a_follower };
		++followerKillCount;
		followerVictoryArmed = true;
		followerCombatEndTimer = 0.0f;
	}

	bool Showcase::IsHumanoid(RE::Actor* a_actor) const
	{
		if (!a_actor) return false;
		auto* race = a_actor->GetRace();
		if (!race) return false;
		if (humanoidKeyword && race->HasKeyword(humanoidKeyword)) return true;
		return race->HasKeywordString("ActorTypeHumanoid");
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
				(currentFollowerFaction && actor->IsInFaction(currentFollowerFaction));
			if (!inParty || actor->IsHostileToActor(player)) continue;
			if (actor->GetPosition().GetSquaredDistance(playerPos) > sqRadius) continue;
			out.push_back(std::move(ptr));
			if (sink) actor->AddAnimationGraphEventSink(sink);
		}
		return out;
	}

	std::vector<std::string> Showcase::GetFollowerNames() const
	{
		std::vector<std::string> names;
		for (const auto& handle : CollectFollowers()) {
			if (auto* actor = handle.get()) {
				const std::string n = actor->GetName();
				if (!n.empty()) names.push_back(n);
			}
		}
		std::sort(names.begin(), names.end());
		names.erase(std::unique(names.begin(), names.end()), names.end());
		return names;
	}

	void Showcase::BeginEncounter(RE::Actor* a_actor)
	{
		if (!a_actor) return;
		captured.clear();
		roster.clear();
		killCount = 0;
		lastVictim.reset();
		(void)CollectFollowers();
		auto* processLists = RE::ProcessLists::GetSingleton();
		if (processLists) {
			const auto sqRadius = Settings::Get().enemySearchRadius * Settings::Get().enemySearchRadius;
			const auto origin = a_actor->GetPosition();
			for (auto& handle : processLists->highActorHandles) {
				auto ptr = handle.get();
				auto* actor = ptr.get();
				if (!actor || actor == a_actor || actor->IsDead() || actor->IsPlayerTeammate()) continue;
				if (actor->GetPosition().GetSquaredDistance(origin) > sqRadius) continue;
				if (!actor->IsHostileToActor(a_actor)) continue;
				roster.push_back(std::move(ptr));
				if (sink) actor->AddAnimationGraphEventSink(sink);
			}
		}
		spdlog::debug("[VictoryEncore] encounter started, roster={}", roster.size());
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

	float Showcase::DetectIntroEnd(const LDASong& a_song)
	{
		if (const auto it = introCache.find(a_song.token); it != introCache.end()) {
			return it->second;
		}
		MusicAnalyzer::Get().Analyze(LDACatalog::Get().MusicPath(a_song));
		const auto& cue = MusicAnalyzer::Get().Cue();
		float intro = cue.detected ? cue.introEnd : 0.0f;
		intro = std::clamp(intro, 0.0f, std::max(0.0f, a_song.duration - 1.0f));
		introCache[a_song.token] = intro;
		spdlog::info("[VictoryEncore] LDA song '{}' token={} duration={:.2f}s intro={:.2f}s",
			a_song.title, a_song.token, a_song.duration, intro);
		return intro;
	}

	void Showcase::BuildMontagePlan(float a_introLength)
	{
		const auto& cfg = Settings::Get();
		plan.clear();
		segmentTimes.clear();
		if (a_introLength <= 0.01f || captured.empty()) {
			spdlog::info("[VictoryEncore] no captured combat action; intro will show beat camera only");
			return;
		}
		const auto scheduled = PlanIntroReplay(captured, a_introLength,
			cfg.finisherPriority, [](const CapturedAction& a) { return a.finisher; });
		plan.reserve(scheduled.actions.size());
		for (const auto& item : scheduled.actions) {
			plan.push_back(captured[item.sourceIndex]);
		}
		segmentTimes = scheduled.startTimes;
		const std::size_t finisherCount = std::count_if(captured.begin(), captured.end(),
			[](const CapturedAction& a) { return a.finisher; });
		spdlog::info("[VictoryEncore] intro replay plan: intro={:.2f}s / {} segments, "
		             "finishers={} climaxFinisher={}",
			a_introLength, plan.size(), finisherCount,
			!plan.empty() && plan.back().finisher);
	}

	void Showcase::StartShowcase(RE::Actor* a_winner, bool a_npcMode)
	{
		const auto& cfg = Settings::Get();
		if (!a_winner || a_winner->IsDead()) return;
		const auto& catalog = LDACatalog::Get();
		const LDASong* song = cfg.danceToken > 0
			? catalog.ByToken(cfg.danceToken)
			: catalog.PickRandom(lastDanceToken);
		if (!song) {
			spdlog::error("[VictoryEncore] no LDA:R song packages found; skipping showcase");
			return;
		}
		if (!LDAAudio::Get().Load(catalog.MusicPath(*song))) {
			return;
		}
		const float intro = DetectIntroEnd(*song);
		currentSong = song;
		lastDanceToken = song->token;
		currentCameraTrack = catalog.LoadCamera(*song);
		currentFacialTrack = catalog.LoadFacial(*song);
		songDuration = song->duration > 0.0f ? song->duration : LDAAudio::Get().Duration();
		introEnd = intro;

		StopPreview();
		RestoreCamera();
		winner = RE::NiPointer<RE::Actor>{ a_winner };
		npcMode = a_npcMode;

		BuildMontagePlan(introEnd);
		planIndex = 0;
		musicTimer = 0.0f;
		montageTime = 0.0f;
		phase = Phase::kMontage;
		phaseTime = 0.0f;

		// The LDA:R dance, music, camera and facial timeline belong to ONE
		// package: start the song and its OAR dance together at t=0. During
		// the intro the kill replay holds the camera; at the verse cue the
		// camera cuts back to the dancer already in sync with her music.
		std::vector<RE::NiPointer<RE::Actor>> performers;
		performers.push_back(RE::NiPointer<RE::Actor>{ a_winner });
		if (!npcMode && cfg.addPartners && !cfg.dancePartners.empty()) {
			for (const auto& handle : CollectFollowers()) {
				auto* f = handle.get();
				if (f && std::find(cfg.dancePartners.begin(), cfg.dancePartners.end(),
					std::string(f->GetName())) != cfg.dancePartners.end()) {
					performers.push_back(handle);
				}
			}
		}
		AddStagePerformers(performers);
		TriggerLDADance(song->token);

		if (!LDAAudio::Get().Play(cfg.musicVolume)) {
			Abort();
			return;
		}
		TriggerSegment(0);
		IntroCamera(a_winner, 0.0f);

		spdlog::info("[VictoryEncore] SHOWCASE START: winner='{}' npcMode={} kills={} "
		             "song='{}' token={} intro={:.2f}s duration={:.2f}s segments={} "
		             "cameraTrack={} facialTrack={}",
			a_winner->GetName(), npcMode, killCount, song->title, song->token,
			introEnd, songDuration, plan.size(), currentCameraTrack.Valid(),
			currentFacialTrack.Valid());
	}

	void Showcase::StartNPCShowcase(RE::Actor* a_killer)
	{
		const auto& cfg = Settings::Get();
		if (!cfg.npcVictory || !a_killer || !IsHumanoid(a_killer)) return;
		if (phase != Phase::kIdle) Abort();
		StartShowcase(a_killer, true);
	}

	void Showcase::AddStagePerformers(const std::vector<RE::NiPointer<RE::Actor>>& a_actors)
	{
		ClearStagePerformers();
		for (const auto& handle : a_actors) {
			auto* actor = handle.get();
			if (!actor) continue;
			if (stagePerformerFaction && !actor->IsInFaction(stagePerformerFaction)) {
				actor->AddToFaction(stagePerformerFaction, 0);
			}
			stagePerformers.push_back(handle);
		}
	}

	void Showcase::ClearStagePerformers()
	{
		for (const auto& handle : stagePerformers) {
			auto* actor = handle.get();
			if (!actor) continue;
			if (stagePerformerFaction && actor->IsInFaction(stagePerformerFaction)) {
				actor->AddToFaction(stagePerformerFaction, -1);
			}
			if (!actor->IsDead()) {
				actor->NotifyAnimationGraph(RE::BSFixedString(kDanceResetEvent));
			}
		}
		stagePerformers.clear();
	}

	void Showcase::TriggerLDADance(int a_token)
	{
		if (danceTokenGlobal) {
			danceTokenGlobal->value = static_cast<float>(a_token);
		}
		for (const auto& handle : stagePerformers) {
			if (auto* actor = handle.get(); actor && !actor->IsDead()) {
				actor->NotifyAnimationGraph(RE::BSFixedString(kDanceResetEvent));
			}
		}
		danceReapplyTimer = 0.0f;
		danceReapplyLeft = 3;
	}

	void Showcase::ClearLDADance()
	{
		if (danceTokenGlobal) {
			danceTokenGlobal->value = 0.0f;
		}
		danceReapplyLeft = 0;
	}

	void Showcase::TriggerSegment(std::size_t a_index)
	{
		if (a_index >= plan.size()) return;
		const auto& item = plan[a_index];
		auto* target = item.holder.get();
		if (!target) target = item.performer.get();
		if (!target && !npcMode && Settings::Get().useCorpseTarget) {
			target = lastVictim.get();
		}
		if (!target) target = winner.get();
		if (!target) return;
		target->NotifyAnimationGraph(RE::BSFixedString(item.event.c_str()));
		introFocus = RE::NiPointer<RE::Actor>{ target };
		spdlog::debug("[VictoryEncore] replay segment {}/{}: {}{} on {}",
			a_index + 1, plan.size(), item.finisher ? "[finisher] " : "[attack] ",
			item.event, target->GetName());
	}

	void Showcase::IntroCamera(RE::Actor* a_target, float a_montageTime)
	{
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!cam || !a_target) return;
		if (!cameraSaved) {
			cameraSaved = true;
			savedFirstPerson = cam->IsInFirstPerson();
			savedWorldFOV = cam->worldFOV;
			savedCameraTarget = cam->cameraTarget;
			if (auto* state = cam->currentState.get();
				state && state->id == RE::CameraState::kThirdPerson) {
				auto* tps = static_cast<RE::ThirdPersonState*>(state);
				savedTranslation = tps->translation;
				savedRotation = tps->rotation;
			}
		}
		const auto base = a_target->GetPosition();
		const RE::NiPoint3 focus{ base.x, base.y, base.z + 105.0f };
		const float angle = a_montageTime * 0.30f + 0.8f;
		const RE::NiPoint3 worldPos{ focus.x + std::cos(angle) * 175.0f,
			focus.y + std::sin(angle) * 175.0f, focus.z + 45.0f };
		LDACameraController::ApplyPose(a_target, worldPos, focus - worldPos, 65.0f);
		cam->cameraTarget = a_target->GetHandle();
		cameraOwned = true;
	}

	void Showcase::StartDance()
	{
		const auto& cfg = Settings::Get();
		auto* center = winner.get();
		if (!center) {
			Abort();
			return;
		}
		// Intro over: hand the camera back to the winner and start the song's
		// authored camera/facial tracks from the current music time.
		RestoreCamera();
		LDACameraController::Get().Start(&currentCameraTrack, center,
			cfg.manualCameraIdleTimeout, cfg.cameraOrbitSpeed);
		LDAFacialController::Get().Start(&currentFacialTrack);
		phase = Phase::kDance;
		phaseTime = 0.0f;
		spdlog::info("[VictoryEncore] DANCE START at {:.2f}s / {:.2f}s song='{}' "
		             "cameraTrack={} facialTrack={}",
			musicTimer, songDuration, currentSong ? currentSong->title : "?",
			currentCameraTrack.Valid(), currentFacialTrack.Valid());
	}

	void Showcase::StartFadeOut()
	{
		phase = Phase::kFadeOut;
		phaseTime = 0.0f;
		LDAAudio::Get().Stop();
		LDACameraController::Get().Stop();
		LDAFacialController::Get().Stop();
		ClearLDADance();
		ClearStagePerformers();
		RestoreCamera();
		spdlog::info("[VictoryEncore] showcase finished (npcMode={})", npcMode);
		winner.reset();
		introFocus.reset();
		npcMode = false;
	}

	void Showcase::Abort()
	{
		LDAAudio::Get().Stop();
		LDACameraController::Get().Stop();
		LDAFacialController::Get().Stop();
		ClearLDADance();
		ClearStagePerformers();
		RestoreCamera();
		phase = Phase::kIdle;
		plan.clear();
		segmentTimes.clear();
		planIndex = 0;
		introFocus.reset();
		winner.reset();
		npcMode = false;
	}

	void Showcase::RestoreCamera()
	{
		if (!cameraSaved) {
			cameraOwned = false;
			return;
		}
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cam->worldFOV = savedWorldFOV;
			cam->cameraTarget = savedCameraTarget;
			if (auto* state = cam->currentState.get();
				state && state->id == RE::CameraState::kThirdPerson) {
				auto* tps = static_cast<RE::ThirdPersonState*>(state);
				tps->translation = savedTranslation;
				tps->rotation = savedRotation;
				tps->currentYaw = std::atan2(savedRotation.y, savedRotation.w) * 2.0f;
				tps->targetYaw = tps->currentYaw;
			}
			if (savedFirstPerson) {
				cam->ForceFirstPerson();
			}
		}
		cameraSaved = false;
		cameraOwned = false;
	}

	void Showcase::ApplyVolumeDelta(float a_delta)
	{
		auto& cfg = Settings::Mutable();
		cfg.musicVolume = std::clamp(cfg.musicVolume + a_delta, 0.0f, 1.0f);
		LDAAudio::Get().SetVolume(cfg.musicVolume);
		Settings::Save();
		spdlog::info("[VictoryEncore] volume {:.0f}%", cfg.musicVolume * 100.0f);
	}

	void Showcase::HandleHotkeys()
	{
		if (phase == Phase::kIdle && !previewMode) {
			spaceWasDown = Platform::IsKeyDown(VK_SPACE);
			volPlusWasDown = Platform::IsKeyDown(VK_ADD);
			volMinusWasDown = Platform::IsKeyDown(VK_SUBTRACT);
			return;
		}
		const bool space = Platform::IsKeyDown(VK_SPACE);
		if (space && !spaceWasDown) {
			spdlog::info("[VictoryEncore] Space pressed: ending music early");
			if (previewMode) StopPreview();
			else StartFadeOut();
		}
		spaceWasDown = space;

		const bool plus = Platform::IsKeyDown(VK_ADD);
		if (plus && !volPlusWasDown) ApplyVolumeDelta(0.05f);
		volPlusWasDown = plus;

		const bool minus = Platform::IsKeyDown(VK_SUBTRACT);
		if (minus && !volMinusWasDown) ApplyVolumeDelta(-0.05f);
		volMinusWasDown = minus;
	}

	void Showcase::UpdateMontage(float a_delta)
	{
		phaseTime += a_delta;
		montageTime += a_delta;
		musicTimer = LDAAudio::Get().Position();

		if (!plan.empty() && segmentTimes.size() == plan.size()) {
			while (planIndex + 1 < plan.size() && montageTime >= segmentTimes[planIndex + 1]) {
				++planIndex;
				TriggerSegment(planIndex);
			}
		}
		if (auto* target = introFocus.get()) {
			IntroCamera(target, montageTime);
		}
		if (montageTime >= introEnd) {
			StartDance();
		}
	}

	void Showcase::UpdateDance(float a_delta)
	{
		phaseTime += a_delta;
		musicTimer = LDAAudio::Get().Position();
		if (auto* center = winner.get()) {
			LDAFacialController::Get().Update(musicTimer, center);
		}
		LDACameraController::Get().Update(musicTimer, a_delta);
		if (danceReapplyLeft > 0) {
			danceReapplyTimer += a_delta;
			if (danceReapplyTimer >= 0.4f) {
				danceReapplyTimer = 0.0f;
				--danceReapplyLeft;
				if (danceTokenGlobal) {
					danceTokenGlobal->value = static_cast<float>(currentSong ? currentSong->token : 0);
				}
				for (const auto& handle : stagePerformers) {
					if (auto* actor = handle.get(); actor && !actor->IsDead()) {
						actor->NotifyAnimationGraph(RE::BSFixedString(kDanceResetEvent));
					}
				}
			}
		}
		if (musicTimer >= songDuration - 0.15f || !LDAAudio::Get().IsPlaying()) {
			StartFadeOut();
		}
	}

	void Showcase::TickPhase(float a_delta, RE::Actor*)
	{
		switch (phase) {
		case Phase::kMontage:
			UpdateMontage(a_delta);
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
		const auto* song = LDACatalog::Get().ByToken(a_token);
		if (!player || player->IsDead() || !song) {
			spdlog::warn("[VictoryEncore] preview song token {} not found", a_token);
			return;
		}
		if (previewMode) StopPreview();
		if (phase != Phase::kIdle) Abort();
		ResolveForms();
		if (!LDAAudio::Get().Load(LDACatalog::Get().MusicPath(*song))) return;
		previewMode = true;
		previewToken = a_token;
		currentSong = song;
		currentCameraTrack = LDACatalog::Get().LoadCamera(*song);
		currentFacialTrack = LDACatalog::Get().LoadFacial(*song);
		songDuration = song->duration > 0.0f ? song->duration : LDAAudio::Get().Duration();
		winner = RE::NiPointer<RE::Actor>{ player };
		AddStagePerformers({ RE::NiPointer<RE::Actor>{ player } });
		TriggerLDADance(song->token);
		if (!LDAAudio::Get().Play(Settings::Get().musicVolume)) {
			StopPreview();
			return;
		}
		LDACameraController::Get().Start(&currentCameraTrack, player,
			Settings::Get().manualCameraIdleTimeout, Settings::Get().cameraOrbitSpeed);
		LDAFacialController::Get().Start(&currentFacialTrack);
		phase = Phase::kDance;
		phaseTime = 0.0f;
		musicTimer = 0.0f;
		spdlog::info("[VictoryEncore] SONG PREVIEW: '{}' token={}", song->title, song->token);
	}

	void Showcase::StopPreview()
	{
		if (!previewMode) return;
		previewMode = false;
		previewToken = 0;
		LDAAudio::Get().Stop();
		LDACameraController::Get().Stop();
		LDAFacialController::Get().Stop();
		ClearLDADance();
		ClearStagePerformers();
		RestoreCamera();
		phase = Phase::kIdle;
		winner.reset();
		spdlog::info("[VictoryEncore] song preview stopped");
	}

	void Showcase::OnFrame(float a_delta)
	{
		clock += a_delta;
		LDAAudio::Get().Update();
		HandleHotkeys();

		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) return;
		if (player->IsDead()) {
			if (!(npcMode && phase != Phase::kIdle)) Abort();
			else TickPhase(a_delta, winner.get());
			if (previewMode) StopPreview();
			return;
		}
		if (previewMode) {
			if (phase == Phase::kDance) UpdateDance(a_delta);
			return;
		}
		if (phase != Phase::kIdle) {
			if (player->IsInCombat() && !npcMode) Abort();
			else TickPhase(a_delta, player);
			return;
		}

		const auto& cfg = Settings::Get();
		if (!cfg.playerVictory && !cfg.followerVictory && !cfg.npcVictory) return;

		const auto& followers = CollectFollowers();
		bool followerInCombat = false;
		if (cfg.followerVictory) {
			for (const auto& handle : followers) {
				if (auto* f = handle.get(); f && f->IsInCombat()) {
					followerInCombat = true;
					break;
				}
			}
		}
		const bool playerInCombat = player->IsInCombat();
		if (playerInCombat && cfg.playerVictory) {
			if (!wasInCombat) {
				BeginEncounter(player);
				victoryArmed = true;
				followerVictoryArmed = false;
			}
			combatEndTimer = 0.0f;
		} else if (followerInCombat && cfg.followerVictory) {
			if (!followerWasInCombat) {
				BeginEncounter(player);
				followerVictoryArmed = true;
				victoryArmed = false;
			}
			followerCombatEndTimer = 0.0f;
		} else if (victoryArmed && cfg.playerVictory) {
			TrackDeaths(player);
			combatEndTimer += a_delta;
			const bool cleared = roster.empty() && !player->GetActorRuntimeData().currentCombatTarget.get();
			if (cleared && combatEndTimer >= cfg.victoryDelay && killCount >= cfg.minKills) {
				StartShowcase(player, false);
			} else if (combatEndTimer > 30.0f) {
				victoryArmed = false;
			}
		} else if (followerVictoryArmed && cfg.followerVictory) {
			TrackDeaths(player);
			followerCombatEndTimer += a_delta;
			const bool cleared = roster.empty();
			if (cleared && followerCombatEndTimer >= cfg.victoryDelay &&
				followerKillCount >= cfg.minKills && lastFollowerKiller.get() &&
				!lastFollowerKiller.get()->IsDead()) {
				StartShowcase(lastFollowerKiller.get(), false);
			} else if (followerCombatEndTimer > 30.0f) {
				followerVictoryArmed = false;
			}
		}
		wasInCombat = playerInCombat;
		followerWasInCombat = followerInCombat;
	}

	void Showcase::OnCameraUpdate(float)
	{
		// Camera pose is written by LDACameraController / IntroCamera right
		// after PlayerCamera::Update, so authored tracks always win this frame.
	}
}
