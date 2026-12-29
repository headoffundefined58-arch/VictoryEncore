#include "PCH.h"

#include "Showcase.h"
#include "Platform.h"
#include "DanceLibrary.h"
#include "MusicAnalyzer.h"
#include "MusicCatalog.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <string>
#include <unordered_map>

namespace
{
	using namespace VE;

	constexpr const char* kKillmoveTable = "Data\\SKSE\\Plugins\\VictoryEncore\\killmoves.txt";
	constexpr const char* kKillmoveTableAlt = "..\\Data\\SKSE\\Plugins\\VictoryEncore\\killmoves.txt";
	constexpr const char* kPluginName = "VictoryEncore.esl";

	// Light-plugin local FormIDs.
	constexpr RE::FormID kLocalFadeUp = 0x003;
	constexpr RE::FormID kLocalStageDim = 0x004;
	constexpr RE::FormID kLocalKillCut = 0x005;
	constexpr RE::FormID kLocalStageKey = 0x006;
	constexpr RE::FormID kLocalStageRim = 0x007;
	constexpr RE::FormID kLocalStageFill = 0x008;
	constexpr RE::FormID kLocalDanceToken = 0x809;
	constexpr RE::FormID kLocalStagePerformer = 0x80A;

	constexpr RE::FormID kVanillaFadeToBlack = 0xF756D;
	constexpr RE::FormID kVanillaFadeUp = 0xF756E;

	constexpr std::size_t kMaxCaptured = 64;
	constexpr const char* kDanceTokenGlobal = "VE_DanceToken";
	constexpr const char* kStagePerformerFaction = "VE_StagePerformer";
	constexpr const char* kDanceResetEvent = "IdleForceDefaultState";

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

	float DegToRad(float a_deg)
	{
		return a_deg * (3.14159265358979323846f / 180.0f);
	}

	float RadToDeg(float a_rad)
	{
		return a_rad * (180.0f / 3.14159265358979323846f);
	}

	RE::NiPoint3 RotateZVec(const RE::NiPoint3& a_v, float a_angle)
	{
		const float c = std::cos(a_angle);
		const float s = std::sin(a_angle);
		return RE::NiPoint3{ a_v.x * c - a_v.y * s, a_v.x * s + a_v.y * c, a_v.z };
	}

	RE::NiMatrix3 RotateEuler(const RE::NiMatrix3& a_base, float a_x, float a_y, float a_z)
	{
		RE::NiMatrix3 delta;
		delta.SetEulerAnglesXYZ(a_x, a_y, a_z);
		return a_base * delta;
	}

	RE::NiQuaternion RotateQuatZ(const RE::NiQuaternion& a_q, float a_angle)
	{
		const float half = a_angle * 0.5f;
		const RE::NiQuaternion r{ std::cos(half), 0.0f, 0.0f, std::sin(half) };
		return RE::NiQuaternion{
			r.w * a_q.w - r.x * a_q.x - r.y * a_q.y - r.z * a_q.z,
			r.w * a_q.x + r.x * a_q.w + r.y * a_q.z - r.z * a_q.y,
			r.w * a_q.y - r.x * a_q.z + r.y * a_q.w + r.z * a_q.x,
			r.w * a_q.z + r.x * a_q.y - r.y * a_q.x + r.z * a_q.w
		};
	}

	RE::NiQuaternion RotateQuatX(const RE::NiQuaternion& a_q, float a_angle)
	{
		const float half = a_angle * 0.5f;
		const RE::NiQuaternion r{ std::cos(half), std::sin(half), 0.0f, 0.0f };
		return RE::NiQuaternion{
			r.w * a_q.w - r.x * a_q.x - r.y * a_q.y - r.z * a_q.z,
			r.w * a_q.x + r.x * a_q.w + r.y * a_q.z - r.z * a_q.y,
			r.w * a_q.y - r.x * a_q.z + r.y * a_q.w + r.z * a_q.x,
			r.w * a_q.z + r.x * a_q.y - r.y * a_q.x + r.z * a_q.w
		};
	}

	template <class T>
	T* LookupLocal(RE::FormID a_local)
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		return dh ? dh->LookupForm<T>(a_local, kPluginName) : nullptr;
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
					// Only humanoid killers trigger the NPC victory showcase (checked inside).
					sc.StartNPCShowcase(killer);
				} else if (killer && killer != player && killer->IsPlayerTeammate() &&
					Settings::Get().followerVictory) {
					// Follower scored a kill: remember it as a victory candidate.
					Showcase::Get().NotifyFollowerKill(killer);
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

	void Showcase::LoadKillmoveTable()
	{
		knownKillmoves.clear();
		std::ifstream f(kKillmoveTable);
		if (!f.is_open()) {
			f.open(kKillmoveTableAlt);
		}
		std::string line;
		while (std::getline(f, line)) {
			if (!line.empty() && line.back() == '\r') {
				line.pop_back();
			}
			if (!line.empty()) {
				knownKillmoves.insert(Lower(line));
			}
		}
		spdlog::info("[VictoryEncore] killmove event table: {} entries", knownKillmoves.size());
	}

	void Showcase::ResolveForms()
	{
		imodFadeUp = LookupLocal<RE::TESImageSpaceModifier>(kLocalFadeUp);
		imodStageDim = LookupLocal<RE::TESImageSpaceModifier>(kLocalStageDim);
		imodKillCut = LookupLocal<RE::TESImageSpaceModifier>(kLocalKillCut);
		stageLightBases[0] = LookupLocal<RE::TESObjectLIGH>(kLocalStageKey);
		stageLightBases[1] = LookupLocal<RE::TESObjectLIGH>(kLocalStageRim);
		stageLightBases[2] = LookupLocal<RE::TESObjectLIGH>(kLocalStageFill);
		stagePerformerFaction = LookupLocal<RE::TESFaction>(kLocalStagePerformer);

		if (!imodFadeUp) {
			imodFadeUp = RE::TESForm::LookupByID<RE::TESImageSpaceModifier>(kVanillaFadeUp);
		}
		danceTokenGlobal = LookupLocal<RE::TESGlobal>(kLocalDanceToken);
		if (!danceTokenGlobal) {
			danceTokenGlobal = RE::TESForm::LookupByEditorID<RE::TESGlobal>(kDanceTokenGlobal);
		}
		if (!stagePerformerFaction) {
			stagePerformerFaction = RE::TESForm::LookupByEditorID<RE::TESFaction>(kStagePerformerFaction);
		}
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
		spdlog::info("[VictoryEncore] forms: fadeUp={} stageDim={} killCut={} "
		             "lights={}/{}/{} danceTokenGlobal={} performerFaction={} humanoidKw={}",
			imodFadeUp != nullptr, imodStageDim != nullptr, imodKillCut != nullptr,
			stageLightBases[0] != nullptr, stageLightBases[1] != nullptr,
			stageLightBases[2] != nullptr, danceTokenGlobal != nullptr,
			stagePerformerFaction != nullptr, humanoidKeyword != nullptr);
	}

	void Showcase::Initialize()
	{
		Settings::Get().Load();
		MusicCatalog::Get().Refresh(Settings::Get());
		MusicCatalog::Get().Select(Settings::Get().musicTrack, Settings::Get());
		LoadKillmoveTable();
		DanceLibrary::Get().Load();
		ResolveForms();
	}

	void Showcase::OnSettingsChanged()
	{
		const auto& cfg = Settings::Get();
		MusicCatalog::Get().Select(cfg.musicTrack, cfg);
		ResolveForms();
		spdlog::info("[VictoryEncore] live settings applied: player={} follower={} npc={} "
		             "danceWithFollowers={} partners={} wheel={} track='{}' music={} lang={}",
			cfg.playerVictory, cfg.followerVictory, cfg.npcVictory,
			cfg.danceWithFollowers, cfg.dancePartners.size(), cfg.songWheel,
			cfg.musicTrack, MusicAnalyzer::Get().Cue().edid, cfg.menuLanguage);
	}

	float Showcase::IntroEnd() const
	{
		const auto& cfg = Settings::Get();
		const auto& cue = MusicAnalyzer::Get().Cue();
		return cfg.autoDetectIntro && cue.detected ? cue.introEnd : cfg.introDuration;
	}

	float Showcase::MusicLen() const
	{
		const auto& cfg = Settings::Get();
		const auto& cue = MusicAnalyzer::Get().Cue();
		return cfg.autoDetectIntro && cue.detected ? cue.duration : cfg.musicDuration;
	}

	float Showcase::BeatBPM() const
	{
		const auto& cfg = Settings::Get();
		const auto& cue = MusicAnalyzer::Get().Cue();
		return cfg.autoBPM && cfg.autoDetectIntro && cue.detected ? cue.bpm : cfg.bpm;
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
		planIndex = 0;
		encoreRequested = false;
		encoreCount = 0;
		hotkeyDownPrev = false;
		activeDanceToken = 0;
		lastDanceToken = 0;
	}

	bool Showcase::IsKillmoveEvent(const char* a_event) const
	{
		if (!a_event || !*a_event) {
			return false;
		}
		const std::string low = Lower(a_event);
		if (!knownKillmoves.contains(low)) {
			return false;
		}
		return low.find("killmove") != std::string::npos ||
		       low.find("killingblow") != std::string::npos ||
		       low.find("decapitat") != std::string::npos;
	}

	bool Showcase::IsNormalAttackEvent(const char* a_event) const
	{
		if (!a_event || !*a_event) {
			return false;
		}
		const std::string low = Lower(a_event);
		// Real animation graph attack events only (never dialogue/voice/state noise).
		static const char* kPrefixes[] = {
			"attackstart", "attackhit", "attackrelease", "attackpowerstart",
			"attackpowerrelease", "attackspinstart", "attackspinrelease",
			"bowrelease", "bowdrawrelease", "castspell", "spellcast",
			"weaponswing", "meleeattack", "unarmedattack", "dualwield"
		};
		for (const char* p : kPrefixes) {
			if (StartsWith(low, p)) {
				return true;
			}
		}
		return false;
	}

	bool Showcase::ShouldCaptureFrom(RE::Actor* a_actor) const
	{
		if (!a_actor) {
			return false;
		}
		const auto& cfg = Settings::Get();
		if (a_actor == RE::PlayerCharacter::GetSingleton()) {
			return cfg.playerVictory;
		}
		if (cfg.followerVictory && a_actor->IsPlayerTeammate()) {
			return true;
		}
		for (const auto& handle : roster) {
			if (handle.get() == a_actor) {
				return true;
			}
		}
		return false;
	}

	void Showcase::RecordAction(const char* a_event, RE::Actor* a_performer)
	{
		if (!a_event || !*a_event || !a_performer || phase != Phase::kIdle || previewMode) {
			return;
		}
		const auto& cfg = Settings::Get();
		if (!cfg.playerVictory && !cfg.followerVictory && !cfg.npcVictory) {
			return;
		}
		const bool finisher = IsKillmoveEvent(a_event);
		const bool attack = !finisher && IsNormalAttackEvent(a_event);
		if (!finisher && !attack) {
			return;
		}
		// Only record actions from actual combat winners (player / follower / engaged combatant).
		if (!ShouldCaptureFrom(a_performer)) {
			return;
		}
		const std::string name(a_event);
		if (!captured.empty() && captured.back().event == name && captured.back().performer.get() == a_performer) {
			return;
		}
		CapturedAction item;
		item.event = name;
		item.finisher = finisher;
		item.performer = RE::NiPointer<RE::Actor>{ a_performer };
		if (captured.size() >= kMaxCaptured) {
			captured.erase(captured.begin());
		}
		captured.push_back(std::move(item));
		if (a_performer->IsPlayerTeammate()) {
			lastFollowerKiller = RE::NiPointer<RE::Actor>{ a_performer };
		}
		spdlog::debug("[VictoryEncore] captured {}: {} ({})",
			finisher ? "finisher" : "attack", name, a_performer->GetName());
	}

	void Showcase::NotifyFollowerKill(RE::Actor* a_follower)
	{
		if (!a_follower || phase != Phase::kIdle) {
			return;
		}
		lastFollowerKiller = RE::NiPointer<RE::Actor>{ a_follower };
		++followerKillCount;
		followerVictoryArmed = true;
		followerCombatEndTimer = 0.0f;
	}

	bool Showcase::IsHumanoid(RE::Actor* a_actor) const
	{
		if (!a_actor) {
			return false;
		}
		auto* race = a_actor->GetRace();
		if (!race) {
			return false;
		}
		if (humanoidKeyword && race->HasKeyword(humanoidKeyword)) {
			return true;
		}
		return race->HasKeywordString("ActorTypeHumanoid");
	}

	std::vector<RE::NiPointer<RE::Actor>> Showcase::CollectFollowers() const
	{
		std::vector<RE::NiPointer<RE::Actor>> out;
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* processLists = RE::ProcessLists::GetSingleton();
		if (!player || !processLists) {
			return out;
		}
		const auto playerPos = player->GetPosition();
		const float radius = Settings::Get().enemySearchRadius;
		const float sqRadius = radius * radius;
		for (auto& handle : processLists->highActorHandles) {
			auto ptr = handle.get();
			auto* actor = ptr.get();
			if (!actor || actor == player || actor->IsDead()) {
				continue;
			}
			if (!actor->IsPlayerTeammate()) {
				continue;
			}
			if (actor->GetPosition().GetSquaredDistance(playerPos) > sqRadius) {
				continue;
			}
			out.push_back(std::move(ptr));
			if (sink) {
				actor->AddAnimationGraphEventSink(sink);
			}
		}
		return out;
	}

	std::vector<std::string> Showcase::GetFollowerNames() const
	{
		std::vector<std::string> names;
		for (const auto& handle : CollectFollowers()) {
			if (auto* actor = handle.get()) {
				const std::string n = actor->GetName();
				if (!n.empty()) {
					names.push_back(n);
				}
			}
		}
		std::sort(names.begin(), names.end());
		names.erase(std::unique(names.begin(), names.end()), names.end());
		return names;
	}

	void Showcase::BeginEncounter(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return;
		}
		captured.clear();
		roster.clear();
		killCount = 0;
		lastVictim.reset();

		// Register followers so their finishers/attacks are captured too.
		CollectFollowers();

		auto* processLists = RE::ProcessLists::GetSingleton();
		if (processLists) {
			const auto sqRadius = Settings::Get().enemySearchRadius * Settings::Get().enemySearchRadius;
			const auto origin = a_actor->GetPosition();
			for (auto& handle : processLists->highActorHandles) {
				auto ptr = handle.get();
				auto* actor = ptr.get();
				if (!actor || actor == a_actor || actor->IsDead()) {
					continue;
				}
				if (actor->IsPlayerTeammate()) {
					continue;
				}
				if (actor->GetPosition().GetSquaredDistance(origin) > sqRadius) {
					continue;
				}
				if (!actor->IsHostileToActor(a_actor)) {
					continue;
				}
				roster.push_back(std::move(ptr));
				if (sink) {
					actor->AddAnimationGraphEventSink(sink);
				}
			}
		}
		spdlog::debug("[VictoryEncore] encounter started, roster={}", roster.size());
	}

	void Showcase::TrackDeaths(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return;
		}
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

	void Showcase::BuildMontagePlan(float a_introEnd)
	{
		const auto& cfg = Settings::Get();
		// Exact introEnd alignment: dance starts on the beat/bar the intro ends.
		const float montageTarget = std::max(0.0f, a_introEnd);
		plan.clear();
		segmentDuration = std::max(0.4f, cfg.killSegmentDuration);
		if (montageTarget <= 0.01f || captured.empty()) {
			spdlog::info("[VictoryEncore] no captured combat action; montage will show beat camera only");
			return;
		}
		const auto count = std::clamp(
			static_cast<std::size_t>(std::ceil(montageTarget / segmentDuration)),
			std::size_t{ 1 }, std::size_t{ 64 });
		segmentDuration = montageTarget / static_cast<float>(count);
		for (std::size_t i = 0; i < count; ++i) {
			plan.push_back(captured[i % captured.size()]);
		}
		spdlog::info("[VictoryEncore] montage plan: {:.2f}s / {} segments x {:.2f}s "
		             "(captured={}, finishers={}, attacks={})",
			montageTarget, plan.size(), segmentDuration, captured.size(),
			std::count_if(captured.begin(), captured.end(), [](const CapturedAction& a) { return a.finisher; }),
			captured.size() - static_cast<std::size_t>(
				std::count_if(captured.begin(), captured.end(), [](const CapturedAction& a) { return a.finisher; })));
	}

	void Showcase::StartShowcase(RE::Actor* a_winner, bool a_npcMode)
	{
		const auto& cfg = Settings::Get();
		if (!a_winner || a_winner->IsDead()) {
			return;
		}
		StopPreview();
		winner = RE::NiPointer<RE::Actor>{ a_winner };
		npcMode = a_npcMode;

		const float introEnd = IntroEnd();
		BuildMontagePlan(introEnd);
		planIndex = 0;
		segmentTimer = 0.0f;
		phase = Phase::kMontage;
		phaseTime = 0.0f;
		montageTime = 0.0f;
		musicTimer = 0.0f;
		encoreRequested = false;
		encoreCount = 0;
		lastEncoreKeyTime = -100.0f;
		victoryArmed = false;
		followerVictoryArmed = false;
		combatEndTimer = 0.0f;
		followerCombatEndTimer = 0.0f;

		SaveCamera();
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cam->cameraTarget = a_winner->GetHandle();
			cam->ForceThirdPerson();
		}
		if (imodStageDim) {
			RE::ImageSpaceModifierInstanceForm::Trigger(imodStageDim, 1.0f, nullptr);
		}
		currentMusicEdid = MusicAnalyzer::Get().Cue().edid.empty()
			? cfg.musicSound : MusicAnalyzer::Get().Cue().edid;
		PlayMusic(musicHandle, currentMusicEdid);
		TriggerSegment(0);

		spdlog::info("[VictoryEncore] SHOWCASE START: winner='{}' npcMode={} kills={} captured={} "
		             "introEnd={:.2f}s segments={} music={} (autoIntro={}, conf={:.2f})",
			a_winner->GetName(), npcMode, killCount, captured.size(), introEnd,
			plan.size(), currentMusicEdid,
			cfg.autoDetectIntro && MusicAnalyzer::Get().Cue().detected,
			MusicAnalyzer::Get().Cue().confidence);
	}

	void Showcase::StartNPCShowcase(RE::Actor* a_killer)
	{
		const auto& cfg = Settings::Get();
		if (!cfg.npcVictory || !a_killer || !IsHumanoid(a_killer)) {
			return;
		}
		if (phase != Phase::kIdle) {
			Abort();
		}
		StartShowcase(a_killer, true);
	}

	void Showcase::TriggerSegment(std::size_t a_index)
	{
		const auto& cfg = Settings::Get();
		if (a_index >= plan.size()) {
			return;
		}
		const auto& item = plan[a_index];
		auto* performer = item.performer.get();
		if (!performer) {
			performer = winner.get();
		}
		if (!performer) {
			return;
		}
		if (cfg.segmentTransitions && plan.size() > 1 && imodKillCut) {
			RE::ImageSpaceModifierInstanceForm::Stop(imodKillCut);
			RE::ImageSpaceModifierInstanceForm::Trigger(imodKillCut, 1.0f, nullptr);
			if (auto* cam = RE::PlayerCamera::GetSingleton()) {
				cam->yaw += DegToRad(18.0f);
			}
		}
		performer->NotifyAnimationGraph(RE::BSFixedString(item.event.c_str()));
		if (!npcMode && cfg.useCorpseTarget && lastVictim.get()) {
			lastVictim.get()->NotifyAnimationGraph(RE::BSFixedString(item.event.c_str()));
		}
		spdlog::debug("[VictoryEncore] replay segment {}/{}: {}{} on {}",
			a_index + 1, plan.size(), item.finisher ? "[finisher] " : "[attack] ",
			item.event, performer->GetName());
	}

	void Showcase::SpawnStageLights(RE::Actor* a_center)
	{
		ClearStageLights();
		if (!a_center) {
			return;
		}
		const auto pos = a_center->GetPosition();
		const auto angle = a_center->GetAngle();
		const float yaw = DegToRad(angle.z);
		const RE::NiPoint3 offsets[3] = {
			RE::NiPoint3{ std::cos(yaw) * 220.0f, std::sin(yaw) * 220.0f, 180.0f },
			RE::NiPoint3{ std::cos(yaw + 2.1f) * 260.0f, std::sin(yaw + 2.1f) * 260.0f, 120.0f },
			RE::NiPoint3{ std::cos(yaw - 2.1f) * 260.0f, std::sin(yaw - 2.1f) * 260.0f, 120.0f },
		};
		for (std::size_t i = 0; i < stageLightBases.size(); ++i) {
			auto* base = stageLightBases[i];
			if (!base) {
				continue;
			}
			auto ref = a_center->PlaceObjectAtMe(base, false);
			if (!ref) {
				continue;
			}
			ref->SetPosition(pos + offsets[i]);
			stageLights.push_back(ref->GetHandle());
		}
		spdlog::info("[VictoryEncore] stage lights spawned: {}", stageLights.size());
	}

	void Showcase::ClearStageLights()
	{
		for (auto& handle : stageLights) {
			if (auto ref = handle.get()) {
				ref->Disable();
			}
		}
		stageLights.clear();
	}

	void Showcase::AddStagePerformers(const std::vector<RE::NiPointer<RE::Actor>>& a_actors)
	{
		ClearStagePerformers();
		for (const auto& handle : a_actors) {
			auto* actor = handle.get();
			if (!actor) {
				continue;
			}
			if (stagePerformerFaction) {
				actor->AddToFaction(stagePerformerFaction, 0);
			}
			stagePerformers.push_back(handle);
		}
	}

	void Showcase::ClearStagePerformers()
	{
		for (const auto& handle : stagePerformers) {
			auto* actor = handle.get();
			if (!actor) {
				continue;
			}
			if (stagePerformerFaction) {
				actor->AddToFaction(stagePerformerFaction, -1);
			}
			ClearCatalogDance(actor);
		}
		stagePerformers.clear();
	}

	void Showcase::StartDance()
	{
		const auto& cfg = Settings::Get();
		auto* center = winner.get();
		if (!center) {
			Abort();
			return;
		}

		// Exact introEnd cue: no blackout. Bright reveal + stage glow only.
		if (imodKillCut) {
			RE::ImageSpaceModifierInstanceForm::Stop(imodKillCut);
		}
		if (imodFadeUp) {
			RE::ImageSpaceModifierInstanceForm::Trigger(imodFadeUp, 1.0f, nullptr);
		}
		if (imodStageDim) {
			RE::ImageSpaceModifierInstanceForm::Stop(imodStageDim);
			RE::ImageSpaceModifierInstanceForm::Trigger(imodStageDim, 1.0f, nullptr);
		}

		// Camera returns to the winner at the exact beat the intro ends.
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cam->cameraTarget = center->GetHandle();
			cam->ForceThirdPerson();
		}

		std::vector<RE::NiPointer<RE::Actor>> performers;
		performers.push_back(RE::NiPointer<RE::Actor>{ center });
		if (!npcMode && cfg.danceWithFollowers && !cfg.dancePartners.empty()) {
			for (const auto& handle : CollectFollowers()) {
				auto* follower = handle.get();
				if (!follower) {
					continue;
				}
				const std::string name = follower->GetName();
				if (std::find(cfg.dancePartners.begin(), cfg.dancePartners.end(), name) != cfg.dancePartners.end()) {
					performers.push_back(handle);
				}
			}
		}
		AddStagePerformers(performers);
		SpawnStageLights(center);

		phase = Phase::kDance;
		phaseTime = 0.0f;
		encoreRequested = false;
		lastEncoreKeyTime = -100.0f;
		hotkeyDownPrev = Platform::IsKeyDown(cfg.encoreKey);

		const auto& lib = DanceLibrary::Get();
		if (cfg.useCatalogDance && !lib.Entries().empty()) {
			const DanceEntry* entry = cfg.danceToken > 0
				? lib.ByToken(cfg.danceToken)
				: lib.PickRandom(lastDanceToken);
			if (entry) {
				activeDanceToken = entry->token;
				lastDanceToken = entry->token;
				if (danceTokenGlobal) {
					danceTokenGlobal->value = static_cast<float>(entry->token);
				}
				for (const auto& handle : performers) {
					if (auto* actor = handle.get()) {
						TriggerCatalogDance(actor, entry->token);
					}
				}
				spdlog::info("[VictoryEncore] random catalog dance: token={} '{}' ({:.1f}s, {}) performers={}",
					entry->token, entry->title, entry->duration, entry->submod, performers.size());
			}
		} else {
			for (const auto& handle : performers) {
				if (auto* actor = handle.get()) {
					actor->NotifyAnimationGraph(RE::BSFixedString(cfg.danceEvent.c_str()));
				}
			}
		}
		spdlog::info("[VictoryEncore] DANCE ON BEAT at introEnd={:.2f}s (music t={:.2f}s/{:.2f}s, "
		             "winner='{}', no blackout)",
			IntroEnd(), musicTimer, MusicLen(), center->GetName());
	}

	void Showcase::TriggerCatalogDance(RE::Actor* a_actor, int a_token)
	{
		if (!a_actor || a_actor->IsDead()) {
			return;
		}
		// LDA-R / Let's Dance Again framework: faction + global token select the
		// single OAR submod; IdleForceDefaultState re-enters MT_Idle so OAR picks it.
		if (stagePerformerFaction && !a_actor->IsInFaction(stagePerformerFaction)) {
			a_actor->AddToFaction(stagePerformerFaction, 0);
		}
		a_actor->NotifyAnimationGraph(RE::BSFixedString(kDanceResetEvent));
		spdlog::debug("[VictoryEncore] trigger catalog dance token={} actor={}",
			a_token, a_actor->GetName());
	}

	void Showcase::ClearCatalogDance(RE::Actor* a_actor)
	{
		if (!a_actor || a_actor->IsDead()) {
			return;
		}
		a_actor->NotifyAnimationGraph(RE::BSFixedString(kDanceResetEvent));
	}

	void Showcase::StartFadeOut()
	{
		phase = Phase::kFadeOut;
		phaseTime = 0.0f;
		StopMusic(musicHandle);
		ClearStageLights();
		RestoreBones();
		activeDanceToken = 0;
		if (danceTokenGlobal) {
			danceTokenGlobal->value = 0.0f;
		}
		ClearStagePerformers();
		if (imodStageDim) {
			RE::ImageSpaceModifierInstanceForm::Stop(imodStageDim);
		}
		if (imodFadeUp) {
			RE::ImageSpaceModifierInstanceForm::Stop(imodFadeUp);
		}
		RestoreCamera();
		spdlog::info("[VictoryEncore] normal stop (encores={}, npcMode={})", encoreCount, npcMode);
		winner.reset();
		npcMode = false;
	}

	void Showcase::Abort()
	{
		StopMusic(musicHandle);
		ClearStageLights();
		RestoreBones();
		activeDanceToken = 0;
		if (danceTokenGlobal) {
			danceTokenGlobal->value = 0.0f;
		}
		ClearStagePerformers();
		if (imodFadeUp) {
			RE::ImageSpaceModifierInstanceForm::Stop(imodFadeUp);
		}
		if (imodStageDim) {
			RE::ImageSpaceModifierInstanceForm::Stop(imodStageDim);
		}
		if (imodKillCut) {
			RE::ImageSpaceModifierInstanceForm::Stop(imodKillCut);
		}
		RestoreCamera();
		if (phase != Phase::kIdle) {
			if (auto* player = RE::PlayerCharacter::GetSingleton(); player && !player->IsDead()) {
				player->NotifyAnimationGraph(RE::BSFixedString(kDanceResetEvent));
			}
		}
		phase = Phase::kIdle;
		plan.clear();
		planIndex = 0;
		encoreRequested = false;
		winner.reset();
		npcMode = false;
	}

	void Showcase::PreviewDance(int a_token)
	{
		if (previewMode) {
			StopPreview();
			return;
		}
		const auto& lib = DanceLibrary::Get();
		const DanceEntry* entry = lib.ByToken(a_token);
		if (!entry) {
			spdlog::warn("[VictoryEncore] preview dance token {} not found", a_token);
			return;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || player->IsDead()) {
			return;
		}
		if (phase != Phase::kIdle) {
			Abort();
		}
		ResolveForms();
		previewMode = true;
		previewToken = a_token;
		activeDanceToken = a_token;
		if (danceTokenGlobal) {
			danceTokenGlobal->value = static_cast<float>(a_token);
		}
		winner = RE::NiPointer<RE::Actor>{ player };
		SaveCamera();
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cam->cameraTarget = player->GetHandle();
			cam->ForceThirdPerson();
		}
		AddStagePerformers({ RE::NiPointer<RE::Actor>{ player } });
		TriggerCatalogDance(player, a_token);
		spdlog::info("[VictoryEncore] DANCE PREVIEW: token={} '{}' ({:.1f}s)",
			a_token, entry->title, entry->duration);
	}

	void Showcase::StopPreview()
	{
		if (!previewMode) {
			return;
		}
		previewMode = false;
		previewToken = 0;
		activeDanceToken = 0;
		ClearStagePerformers();
		if (danceTokenGlobal) {
			danceTokenGlobal->value = 0.0f;
		}
		RestoreCamera();
		winner.reset();
		spdlog::info("[VictoryEncore] dance preview stopped");
	}

	bool Showcase::PlayMusic(RE::BSSoundHandle& a_handle, const std::string& a_edid)
	{
		if (a_edid.empty()) {
			return false;
		}
		auto* mgr = RE::BSAudioManager::GetSingleton();
		if (!mgr) {
			spdlog::warn("[VictoryEncore] BSAudioManager unavailable");
			return false;
		}
		a_handle.Stop();
		mgr->BuildSoundDataFromEditorID(a_handle, a_edid.c_str(), 0x1A);
		if (!a_handle.IsValid()) {
			spdlog::warn("[VictoryEncore] sound EDID '{}' not found", a_edid);
			return false;
		}
		const float vol = Settings::Get().musicVolume;
		a_handle.SetVolume(vol);
		const bool ok = a_handle.Play();
		a_handle.SetVolume(vol);
		spdlog::debug("[VictoryEncore] play '{}' ok={}", a_edid, ok);
		return ok;
	}

	void Showcase::StopMusic(RE::BSSoundHandle& a_handle)
	{
		if (a_handle.IsValid()) {
			a_handle.FadeOutAndRelease(300);
		}
	}

	void Showcase::SaveCamera()
	{
		if (cameraSaved) {
			return;
		}
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cameraSaved = true;
			savedFirstPerson = cam->IsInFirstPerson();
			savedWorldFOV = cam->worldFOV;
			savedCameraTarget = cam->cameraTarget;
		}
	}

	void Showcase::RestoreCamera()
	{
		if (!cameraSaved) {
			return;
		}
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cam->worldFOV = savedWorldFOV;
			cam->cameraTarget = savedCameraTarget;
			if (savedFirstPerson) {
				cam->ForceFirstPerson();
			}
		}
		cameraSaved = false;
	}

	void Showcase::ApplyProceduralDance(RE::Actor* a_centerActor)
	{
		const auto& cfg = Settings::Get();
		if (npcMode || activeDanceToken != 0 || !cfg.danceEvent.empty()) {
			return;  // ported OAR dance or external behavior event drives the dance
		}
		auto* node3d = a_centerActor ? a_centerActor->Get3D(false) : nullptr;
		if (!node3d) {
			return;
		}
		static const char* kBoneNames[] = {
			"NPC COM [COM ]",
			"NPC Spine1 [Spn1]",
			"NPC Spine2 [Spn2]",
			"NPC Head [Head]",
			"Bip01 L UpperArm",
			"Bip01 R UpperArm"
		};
		if (!bonesSaved) {
			bonesSaved = true;
			savedBones.clear();
			for (const char* name : kBoneNames) {
				auto* bone = node3d->GetObjectByName(RE::BSFixedString(name));
				if (bone) {
					savedBones.emplace(bone, SavedBone{ bone->local.translate, bone->local.rotate });
				}
			}
		}

		const float beat = clock * BeatBPM() / 60.0f;
		const float phase = beat * 6.28318530718f;
		const float bounce = std::abs(std::sin(phase)) * 5.5f;
		const float sway = std::sin(phase * 0.5f) * 7.0f;
		const float twist = std::sin(phase * 0.5f) * 0.18f;
		const float nod = std::sin(phase) * 0.10f;
		const float arm = std::sin(phase) * 0.32f;
		const float intensity = std::clamp(cfg.stageLightIntensity / 2.5f, 0.3f, 1.5f);

		std::size_t idx = 0;
		for (const char* name : kBoneNames) {
			auto* bone = node3d->GetObjectByName(RE::BSFixedString(name));
			if (!bone) {
				++idx;
				continue;
			}
			const auto it = savedBones.find(bone);
			if (it == savedBones.end()) {
				++idx;
				continue;
			}
			auto tr = it->second.translate;
			auto rot = it->second.rotate;
			switch (idx) {
			case 0:
				tr.z += bounce * intensity;
				tr.x += sway * intensity;
				rot = RotateEuler(rot, 0.0f, 0.0f, twist);
				break;
			case 1:
				rot = RotateEuler(rot, nod * 0.25f, 0.0f, -twist * 0.6f);
				break;
			case 2:
				rot = RotateEuler(rot, 0.0f, 0.0f, twist * 0.8f);
				break;
			case 3:
				rot = RotateEuler(rot, nod, 0.0f, 0.0f);
				break;
			case 4:
			case 5:
				rot = RotateEuler(rot, (idx == 4 ? arm : -arm), 0.0f, 0.0f);
				break;
			default:
				break;
			}
			bone->local.translate = tr;
			bone->local.rotate = rot;
			++idx;
		}
	}

	void Showcase::RestoreBones()
	{
		if (!bonesSaved) {
			return;
		}
		for (const auto& [bone, saved] : savedBones) {
			bone->local.translate = saved.translate;
			bone->local.rotate = saved.rotate;
		}
		savedBones.clear();
		bonesSaved = false;
	}

	void Showcase::UpdateMontage(float a_delta)
	{
		const auto& cfg = Settings::Get();
		phaseTime += a_delta;
		montageTime += a_delta;
		musicTimer += a_delta;

		// Exact introEnd cutover - no blackout gap, dance begins on this frame.
		if (montageTime >= IntroEnd()) {
			StartDance();
			return;
		}
		if (!plan.empty() && segmentDuration > 0.0f) {
			const auto next = static_cast<std::size_t>(montageTime / segmentDuration);
			while (planIndex < next && planIndex < plan.size()) {
				++planIndex;
				if (planIndex < plan.size()) {
					TriggerSegment(planIndex);
				}
			}
			segmentTimer = montageTime - static_cast<float>(planIndex) * segmentDuration;
		}
	}

	void Showcase::UpdateDance(float a_delta)
	{
		const auto& cfg = Settings::Get();
		phaseTime += a_delta;
		musicTimer += a_delta;
		ApplyProceduralDance(winner.get());

		const bool keyDown = Platform::IsKeyDown(cfg.encoreKey);
		if (keyDown && !hotkeyDownPrev) {
			lastEncoreKeyTime = clock;
			encoreRequested = true;
			spdlog::info("[VictoryEncore] encore key pressed -> will not stop dance/music");
		}
		hotkeyDownPrev = keyDown;

		const bool keepGoing = keyDown || encoreRequested ||
			(clock - lastEncoreKeyTime <= cfg.encoreWindow);
		if (musicTimer >= MusicLen()) {
			if (keepGoing) {
				musicTimer = 0.0f;
				PlayMusic(musicHandle, currentMusicEdid);
				encoreRequested = false;
				++encoreCount;
				spdlog::info("[VictoryEncore] ENCORE #{}: continuing dance + music", encoreCount);
			} else {
				StartFadeOut();
			}
		}
	}

	void Showcase::ProtectCamera(RE::PlayerCamera* a_cam, RE::ThirdPersonState* a_tps)
	{
		auto* w = winner.get();
		if (!w || !a_tps || !a_cam) {
			return;
		}
		const auto base = w->GetPosition();
		const RE::NiPoint3 focus{ base.x, base.y, base.z + 105.0f };
		RE::NiPoint3 camPos = focus + a_tps->translation;

		// Keep camera in front of walls / collision reported by ThirdPersonState.
		if (std::isfinite(a_tps->collisionPosValid) && a_tps->collisionPosValid > 0.5f) {
			const auto hit = a_tps->collisionPos;
			const float maxDist = std::max(110.0f, focus.GetDistance(hit) - 12.0f);
			const float curDist = focus.GetDistance(camPos);
			if (curDist > maxDist && curDist > 1e-3f) {
				camPos = focus + a_tps->translation * (maxDist / curDist);
			}
			if (camPos.z < hit.z + 12.0f) {
				camPos.z = hit.z + 12.0f;
			}
		}

		// Minimum orbit distance so the camera never clips into the winner.
		constexpr float kMinDist = 105.0f;
		float dist = focus.GetDistance(camPos);
		if (dist < kMinDist) {
			if (dist < 1e-3f) {
				camPos = focus + RE::NiPoint3{ -kMinDist, 0.0f, 40.0f };
			} else {
				camPos = focus + (camPos - focus) * (kMinDist / dist);
			}
			dist = kMinDist;
		}

		// Repel from each dancer's head / torso volume.
		constexpr float kBodyRadius = 58.0f;
		for (const auto& handle : stagePerformers) {
			auto* actor = handle.get();
			if (!actor) {
				continue;
			}
			const auto p = actor->GetPosition();
			const RE::NiPoint3 center{ p.x, p.y, p.z + 95.0f };
			const RE::NiPoint3 diff = camPos - center;
			const float d = diff.Length();
			if (d < kBodyRadius && d > 1e-3f) {
				camPos = center + diff * (kBodyRadius / d);
			}
		}

		// Never dip below the winner's feet.
		camPos.z = std::max(camPos.z, base.z + 22.0f);
		a_tps->translation = camPos - focus;
	}

	void Showcase::ApplyCamera(float a_delta)
	{
		const auto& cfg = Settings::Get();
		const bool active = phase == Phase::kMontage || phase == Phase::kDance || previewMode;
		if (!active) {
			return;
		}
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!cam) {
			return;
		}
		auto* state = cam->currentState.get();
		if (!state || state->id != RE::CameraState::kThirdPerson) {
			return;
		}
		auto* tps = static_cast<RE::ThirdPersonState*>(state);

		const float beatPos = std::fmod(clock * BeatBPM() / 60.0f, 1.0f);
		const float beatPulse = std::exp(-beatPos * 6.0f);

		if (cfg.beatShakeStrength > 0.001f) {
			const float amp = cfg.beatShakeStrength * (0.20f + 0.80f * beatPulse);
			tps->translation += RE::NiPoint3{
				std::sin(clock * 9.7f) * amp * 7.0f,
				std::cos(clock * 7.3f) * amp * 7.0f,
				std::sin(clock * 12.1f) * amp * 3.5f
			};
			tps->rotation = RotateQuatX(RotateQuatZ(tps->rotation, std::sin(clock * 8.3f) * amp * 0.016f),
				std::cos(clock * 10.1f) * amp * 0.012f);
		}

		if (cfg.dollyZoomStrength > 0.001f) {
			const float dolly = phase == Phase::kMontage
				? 1.0f + cfg.dollyZoomStrength * (0.34f * std::sin(clock * 1.55f) + 0.06f * beatPulse)
				: 1.0f + cfg.dollyZoomStrength * (0.12f * std::sin(clock * 0.85f) + 0.03f * beatPulse);
			const float safeDolly = std::clamp(dolly, 0.55f, 1.65f);
			tps->translation = tps->translation * safeDolly;
			const float baseFov = std::clamp(savedWorldFOV, 45.0f, 110.0f);
			const float targetFov = RadToDeg(2.0f * std::atan(
				std::tan(DegToRad(baseFov) * 0.5f) / safeDolly));
			cam->worldFOV = std::clamp(targetFov, 35.0f, 100.0f);
		}

		if (cfg.cameraOrbitSpeed > 0.001f) {
			float speed = cfg.cameraOrbitSpeed;
			if (phase == Phase::kMontage && segmentTimer < 0.25f) {
				speed *= 2.5f;
			}
			const float angle = DegToRad(speed * a_delta);
			tps->translation = RotateZVec(tps->translation, angle);
			tps->rotation = RotateQuatZ(tps->rotation, angle);
		}

		if (phase == Phase::kDance || previewMode) {
			ProtectCamera(cam, tps);
		}
	}

	void Showcase::TickPhase(float a_delta, RE::Actor* a_centerActor)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		switch (phase) {
		case Phase::kMontage:
			UpdateMontage(a_delta);
			break;
		case Phase::kDance:
			UpdateDance(a_delta);
			break;
		case Phase::kFadeOut:
			phaseTime += a_delta;
			if (phaseTime >= 0.65f) {
				phase = Phase::kIdle;
			}
			break;
		case Phase::kIdle:
			break;
		}
		(void)a_centerActor;
		(void)player;
	}

	void Showcase::OnFrame(float a_delta)
	{
		const auto& cfg = Settings::Get();
		clock += a_delta;

		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return;
		}
		if (player->IsDead()) {
			// Player-death NPC showcase must still advance while the player is dead.
			if (npcMode && phase != Phase::kIdle) {
				TickPhase(a_delta, winner.get());
			} else if (phase != Phase::kIdle) {
				Abort();
			}
			if (previewMode) {
				StopPreview();
			}
			return;
		}

		if (previewMode) {
			if (!cfg.playerVictory) {
				StopPreview();
			}
			return;
		}

		if (phase != Phase::kIdle) {
			if (player->IsInCombat() && !npcMode) {
				Abort();
			} else {
				TickPhase(a_delta, player);
			}
			return;
		}

		if (!cfg.playerVictory && !cfg.followerVictory && !cfg.npcVictory) {
			return;
		}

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
				spdlog::debug("[VictoryEncore] player victory window expired");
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
				spdlog::debug("[VictoryEncore] follower victory window expired");
			}
		}

		wasInCombat = playerInCombat;
		followerWasInCombat = followerInCombat;
	}

	void Showcase::OnCameraUpdate(float a_delta)
	{
		ApplyCamera(a_delta);
	}
}
