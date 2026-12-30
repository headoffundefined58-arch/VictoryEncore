#include "PCH.h"

#include "Showcase.h"
#include "LDAAudio.h"
#include "LDACamera.h"
#include "LDAAnimationClock.h"
#include "LDAFacial.h"
#include "MusicAnalyzer.h"
#include "Platform.h"
#include "ReplayPlanner.h"
#include "SMFMenu.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <string>
#include <string_view>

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

		if (!oarAnimations) {
			if (auto* mod = ::GetModuleHandleW(L"OpenAnimationReplacer.dll")) {
				const auto request = reinterpret_cast<OAR_API::Animations::_RequestPluginAPI_Animations>(
					::GetProcAddress(mod, "RequestPluginAPI_Animations"));
				if (request) {
					oarAnimations = request(OAR_API::Animations::InterfaceVersion::V1,
						"VictoryEncore", REL::Version{ 1, 0, 0, 0 });
				}
			}
		}
		LDAAnimationClock::Get().SetOAR(oarAnimations);
		LDAAnimationClock::Get().Install();
		spdlog::info("[VictoryEncore] OAR animations API={}", oarAnimations != nullptr);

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
		LDAAudio::Get().SetVolume(cfg.VolumeRatio());
		LDACatalog::Get().Load(cfg.ldaRoot);
		spdlog::info("[VictoryEncore] settings applied: player={} follower={} npc={} volume={}%",
			cfg.playerVictory, cfg.followerVictory, cfg.npcVictory, cfg.musicVolumePct);
	}

	void Showcase::Reset()
	{
		Abort();
		StopPreview();
		victoryArmed = false;
		combatEndTimer = 0.0f;
		roster.clear();
		captured.clear();
		lastVictim.reset();
		lastFollowerKiller.reset();
		lastAllyCombatant.reset();
		killCount = 0;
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
		if (cfg.npcVictory && lastAllyCombatant.get() == a_actor) return true;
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
	}

	bool Showcase::IsHumanoid(RE::Actor* a_actor) const
	{
		if (!a_actor) return false;
		auto* race = a_actor->GetRace();
		if (!race) return false;
		if (humanoidKeyword && race->HasKeyword(humanoidKeyword)) return true;
		return race->HasKeywordString("ActorTypeHumanoid");
	}

	const void* Showcase::CharacterInstance(RE::Actor* a_actor)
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
		const auto followers = CollectFollowers();
		auto* processLists = RE::ProcessLists::GetSingleton();
		if (processLists) {
			const auto sqRadius = Settings::Get().enemySearchRadius * Settings::Get().enemySearchRadius;
			const auto origin = a_actor->GetPosition();
			for (auto& handle : processLists->highActorHandles) {
				auto ptr = handle.get();
				auto* actor = ptr.get();
				if (!actor || actor == a_actor || actor->IsDead() || actor->IsPlayerTeammate()) continue;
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
		std::vector<const void*> characters;
		for (const auto& handle : stagePerformers) {
			if (auto* actor = handle.get()) {
				if (const void* ch = CharacterInstance(actor)) characters.push_back(ch);
			}
		}
		++danceEpoch;
		LDAAnimationClock::Get().Start(danceEpoch, characters, song->oarSubmod, songDuration);
		TriggerLDADance(song->token);

		if (!LDAAudio::Get().Play(cfg.VolumeRatio())) {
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
				// OAR caches condition results per actor; clearing is required
				// before IdleForceDefaultState so DS_* replacements take effect.
				if (oarAnimations) oarAnimations->ClearConditionStateData(actor);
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
		LDAAnimationClock::Get().Stop();
		for (const auto& handle : stagePerformers) {
			if (auto* actor = handle.get(); !actor->IsDead()) {
				if (oarAnimations) oarAnimations->ClearConditionStateData(actor);
				actor->NotifyAnimationGraph(RE::BSFixedString(kDanceResetEvent));
			}
		}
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
		LDAAnimationClock::Get().Stop();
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
		LDAAnimationClock::Get().Stop();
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

	void Showcase::ApplyVolumeDelta(int a_step)
	{
		auto& cfg = Settings::Mutable();
		cfg.musicVolumePct = std::clamp(cfg.musicVolumePct + a_step, 0, 100);
		LDAAudio::Get().SetVolume(cfg.VolumeRatio());
		SMFMenu::ShowVolumeToast(cfg.musicVolumePct);
		Settings::Save();
		spdlog::info("[VictoryEncore] volume {}%", cfg.musicVolumePct);
	}

	void Showcase::HandleHotkeys(float a_delta)
	{
		if (phase == Phase::kIdle && !previewMode) {
			spaceWasDown = Platform::IsKeyDown(VK_SPACE);
			volPlusWasDown = Platform::IsKeyDown(VK_ADD);
			volMinusWasDown = Platform::IsKeyDown(VK_SUBTRACT);
			volumeHoldTimer = 0.0f;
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
		const bool minus = Platform::IsKeyDown(VK_SUBTRACT);
		const bool initialPress = (plus && !volPlusWasDown) || (minus && !volMinusWasDown);
		if (plus || minus) {
			bool trigger = initialPress;
			if (!initialPress) {
				volumeHoldTimer += a_delta;
				if (volumeHoldTimer >= 0.16f) {
					volumeHoldTimer = 0.0f;
					trigger = true;
				}
			} else {
				volumeHoldTimer = 0.0f;
			}
			if (trigger) ApplyVolumeDelta(plus ? 5 : -5);
		} else {
			volumeHoldTimer = 0.0f;
		}
		volPlusWasDown = plus;
		volMinusWasDown = minus;
	}

	void Showcase::UpdateMontage(float a_delta)
	{
		phaseTime += a_delta;
		montageTime += a_delta;
		musicTimer = LDAAudio::Get().Position();
		LDAAnimationClock::Get().SetSeconds(musicTimer);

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
		LDAAnimationClock::Get().SetSeconds(musicTimer);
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
						if (oarAnimations) oarAnimations->ClearConditionStateData(actor);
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
		if (const void* ch = CharacterInstance(player)) {
			++danceEpoch;
			LDAAnimationClock::Get().Start(danceEpoch, { ch }, song->oarSubmod, songDuration);
		}
		TriggerLDADance(song->token);
		if (!LDAAudio::Get().Play(Settings::Get().VolumeRatio())) {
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
		LDAAnimationClock::Get().Stop();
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
		HandleHotkeys(a_delta);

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

		const auto followers = CollectFollowers();
		bool followerInCombat = false;
		for (const auto& handle : followers) {
			if (auto* f = handle.get(); f && f->IsInCombat()) {
				followerInCombat = true;
				break;
			}
		}

		// Group combat: any hostile actor near the player fighting the player's
		// party (player, followers, or allied NPCs) arms the victory check.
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
			if (a_actor->IsHostileToActor(player)) return true;
			for (const auto& handle : followers) {
				if (auto* f = const_cast<RE::Actor*>(handle.get()); f && a_actor->IsHostileToActor(f)) return true;
			}
			return false;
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
					if (sink) target->AddAnimationGraphEventSink(sink);
					npcPartyInCombat = true;
				}
			}
		}

		const bool playerInCombat = player->IsInCombat();
		const bool partyInCombat = (cfg.playerVictory && playerInCombat) ||
		                           (cfg.followerVictory && followerInCombat) ||
		                           (cfg.npcVictory && npcPartyInCombat) ||
		                           (!activeHostiles.empty() && (cfg.playerVictory || cfg.followerVictory));

		if (partyInCombat) {
			if (!victoryArmed) {
				BeginEncounter(player);
				victoryArmed = true;
			}
			combatEndTimer = 0.0f;
		} else if (victoryArmed) {
			TrackDeaths(player);
			combatEndTimer += a_delta;
			const bool cleared = roster.empty() && activeHostiles.empty() &&
				!player->GetActorRuntimeData().currentCombatTarget.get();
			if (cleared && combatEndTimer >= cfg.victoryDelay && killCount >= cfg.minKills) {
				RE::Actor* winnerActor = nullptr;
				if (cfg.playerVictory && !player->IsDead()) winnerActor = player;
				else if (cfg.followerVictory && lastFollowerKiller.get() && !lastFollowerKiller.get()->IsDead())
					winnerActor = lastFollowerKiller.get();
				else if (cfg.npcVictory && lastAllyCombatant.get() && !lastAllyCombatant.get()->IsDead())
					winnerActor = lastAllyCombatant.get();
				if (winnerActor) StartShowcase(winnerActor, winnerActor != player);
			} else if (combatEndTimer > 30.0f) {
				victoryArmed = false;
			}
		}
	}

	void Showcase::OnCameraUpdate(float)
	{
		// Camera pose is written by LDACameraController / IntroCamera right
		// after PlayerCamera::Update, so authored tracks always win this frame.
	}
}
