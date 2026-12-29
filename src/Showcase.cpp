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

	// FormIDs inside VictoryEncore.esl (light plugin local IDs).
	constexpr RE::FormID kLocalBlackout = 0x002;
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
	constexpr float kBlackoutDuration = 0.55f;
	constexpr const char* kDanceTokenGlobal = "VE_DanceToken";
	constexpr const char* kStagePerformerFaction = "VE_StagePerformer";
	constexpr const char* kFNISaaMtidle = "FNISaa_mtidle";

	std::string Lower(std::string a_value)
	{
		std::transform(a_value.begin(), a_value.end(), a_value.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return a_value;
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
				if (actor && Showcase::Get().ShouldCaptureFrom(actor)) {
					Showcase::Get().RecordKillmove(a_event->tag.c_str(), actor);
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
			if (a_event && a_event->dead) {
				auto* dying = a_event->actorDying.get();
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (dying == player && a_event->actorKiller.get()) {
					auto* killer = a_event->actorKiller.get()->As<RE::Actor>();
					if (killer && !killer->IsPlayerTeammate() && killer != player) {
						Showcase::Get().StartKillerShowcase(killer);
					}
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
		imodBlackout = LookupLocal<RE::TESImageSpaceModifier>(kLocalBlackout);
		imodFadeUp = LookupLocal<RE::TESImageSpaceModifier>(kLocalFadeUp);
		imodStageDim = LookupLocal<RE::TESImageSpaceModifier>(kLocalStageDim);
		imodKillCut = LookupLocal<RE::TESImageSpaceModifier>(kLocalKillCut);
		stageLightBases[0] = LookupLocal<RE::TESObjectLIGH>(kLocalStageKey);
		stageLightBases[1] = LookupLocal<RE::TESObjectLIGH>(kLocalStageRim);
		stageLightBases[2] = LookupLocal<RE::TESObjectLIGH>(kLocalStageFill);
		stagePerformerFaction = LookupLocal<RE::TESFaction>(kLocalStagePerformer);

		if (!imodBlackout) {
			imodBlackout = RE::TESForm::LookupByID<RE::TESImageSpaceModifier>(kVanillaFadeToBlack);
		}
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
		spdlog::info("[VictoryEncore] forms: blackout={} fadeUp={} stageDim={} killCut={} "
		             "lights={}/{}/{} danceTokenGlobal={} performerFaction={} humanoidKw={}",
			imodBlackout != nullptr, imodFadeUp != nullptr, imodStageDim != nullptr,
			imodKillCut != nullptr, stageLightBases[0] != nullptr,
			stageLightBases[1] != nullptr, stageLightBases[2] != nullptr,
			danceTokenGlobal != nullptr, stagePerformerFaction != nullptr,
			humanoidKeyword != nullptr);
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
		spdlog::info("[VictoryEncore] live settings applied: followers={} killerShowcase={} "
		             "track='{}' music={} lang={}",
			cfg.includeFollowers, cfg.killerVictoryShowcase, cfg.musicTrack,
			MusicAnalyzer::Get().Cue().edid, cfg.menuLanguage);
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
		wasInCombat = false;
		victoryArmed = false;
		combatEndTimer = 0.0f;
		roster.clear();
		captured.clear();
		lastVictim.reset();
		killerMode = false;
		killerActor.reset();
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
		// Only real VioLens / vanilla killmove animation graph events; never
		// voice lines, dialogue tags or generic state notifications.
		if (!knownKillmoves.contains(low)) {
			return false;
		}
		return low.find("killmove") != std::string::npos ||
		       low.find("killingblow") != std::string::npos ||
		       low.find("decapitat") != std::string::npos;
	}

	bool Showcase::ShouldCaptureFrom(RE::Actor* a_actor) const
	{
		if (!a_actor) {
			return false;
		}
		if (a_actor == RE::PlayerCharacter::GetSingleton()) {
			return true;
		}
		if (Settings::Get().includeFollowers && a_actor->IsPlayerTeammate()) {
			return true;
		}
		for (const auto& handle : roster) {
			if (handle.get() == a_actor) {
				return true;
			}
		}
		return false;
	}

	void Showcase::RecordKillmove(const char* a_event, RE::Actor* a_performer)
	{
		if (!Settings::Get().enabled || phase != Phase::kIdle || killerMode) {
			return;
		}
		if (!IsKillmoveEvent(a_event)) {
			return;
		}
		std::string name(a_event);
		if (!captured.empty() && captured.back().event == name) {
			return;
		}
		CapturedKillmove item;
		item.event = std::move(name);
		if (a_performer) {
			item.performer = RE::NiPointer<RE::Actor>{ a_performer };
		}
		if (captured.size() >= kMaxCaptured) {
			captured.erase(captured.begin());
		}
		captured.push_back(std::move(item));
		spdlog::info("[VictoryEncore] captured real killmove animation: {} (performer={})",
			a_event, a_performer ? a_performer->GetName() : "player");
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

	std::vector<RE::NiPointer<RE::Actor>> Showcase::CollectFollowers(RE::PlayerCharacter* a_player) const
	{
		std::vector<RE::NiPointer<RE::Actor>> out;
		if (!Settings::Get().includeFollowers) {
			return out;
		}
		auto* processLists = RE::ProcessLists::GetSingleton();
		if (!processLists) {
			return out;
		}
		const auto playerPos = a_player->GetPosition();
		const float radius = Settings::Get().enemySearchRadius;
		const float sqRadius = radius * radius;
		for (auto& handle : processLists->highActorHandles) {
			auto ptr = handle.get();
			auto* actor = ptr.get();
			if (!actor || actor == a_player || actor->IsDead()) {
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

	void Showcase::BeginEncounter(RE::PlayerCharacter* a_player)
	{
		captured.clear();
		roster.clear();
		killCount = 0;
		lastVictim.reset();

		// Register followers even when they are outside the enemy search radius.
		CollectFollowers(a_player);

		auto* processLists = RE::ProcessLists::GetSingleton();
		if (processLists) {
			const auto sqRadius = Settings::Get().enemySearchRadius * Settings::Get().enemySearchRadius;
			const auto playerPos = a_player->GetPosition();
			for (auto& handle : processLists->highActorHandles) {
				auto ptr = handle.get();
				auto* actor = ptr.get();
				if (!actor || actor == a_player || actor->IsDead()) {
					continue;
				}
				if (actor->IsPlayerTeammate()) {
					continue;
				}
				if (actor->GetPosition().GetSquaredDistance(playerPos) > sqRadius) {
					continue;
				}
				if (!actor->IsHostileToActor(a_player)) {
					continue;
				}
				roster.push_back(std::move(ptr));
				if (sink) {
					actor->AddAnimationGraphEventSink(sink);
				}
			}
		}
		spdlog::debug("[VictoryEncore] encounter started, roster={} followers={}",
			roster.size(), Settings::Get().includeFollowers ? CollectFollowers(a_player).size() : 0);
	}

	void Showcase::TrackDeaths(RE::PlayerCharacter* a_player)
	{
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
			if (actor->GetPosition().GetSquaredDistance(a_player->GetPosition()) > sqRadius * 4.0f) {
				it = roster.erase(it);
				continue;
			}
			++it;
		}
	}

	void Showcase::BuildMontagePlan(float a_introEnd)
	{
		const auto& cfg = Settings::Get();
		const float montageTarget = std::max(0.0f, a_introEnd - kBlackoutDuration);
		plan.clear();
		segmentDuration = cfg.killSegmentDuration;
		if (montageTarget <= 0.01f || captured.empty()) {
			spdlog::info("[VictoryEncore] no real killmove captured; montage will show beat camera only");
			return;
		}
		const auto count = std::clamp(
			static_cast<std::size_t>(std::ceil(montageTarget / std::max(0.4f, cfg.killSegmentDuration))),
			std::size_t{ 1 }, std::size_t{ 64 });
		segmentDuration = std::max(0.4f, montageTarget / static_cast<float>(count));
		for (std::size_t i = 0; i < count; ++i) {
			plan.push_back(captured[i % captured.size()]);
		}
		spdlog::info("[VictoryEncore] montage plan: {:.2f}s / {} segments x {:.2f}s (captured={})",
			montageTarget, plan.size(), segmentDuration, captured.size());
	}

	void Showcase::StartShowcase(RE::PlayerCharacter* a_player)
	{
		const auto& cfg = Settings::Get();
		if (!cfg.enabled) {
			return;
		}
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
		combatEndTimer = 0.0f;
		killerMode = false;

		SaveCamera();
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cam->ForceThirdPerson();
		}
		if (imodStageDim) {
			RE::ImageSpaceModifierInstanceForm::Trigger(imodStageDim, 1.0f, nullptr);
		}
		currentMusicEdid = MusicAnalyzer::Get().Cue().edid;
		if (currentMusicEdid.empty()) {
			currentMusicEdid = cfg.musicSound;
		}
		PlayMusic(musicHandle, currentMusicEdid);
		TriggerSegment(0, a_player);

		spdlog::info("[VictoryEncore] SHOWCASE START: kills={} captured={} introEnd={:.2f}s "
		             "montage={:.2f}s segments={} music={} (autoIntro={}, conf={:.2f}, followers={})",
			killCount, captured.size(), introEnd, std::max(0.0f, introEnd - kBlackoutDuration),
			plan.size(), currentMusicEdid, cfg.autoDetectIntro && MusicAnalyzer::Get().Cue().detected,
			MusicAnalyzer::Get().Cue().confidence, cfg.includeFollowers);
	}

	void Showcase::StartKillerShowcase(RE::Actor* a_killer)
	{
		const auto& cfg = Settings::Get();
		if (!cfg.enabled || !cfg.killerVictoryShowcase || !a_killer || !IsHumanoid(a_killer)) {
			return;
		}
		if (phase != Phase::kIdle) {
			Abort();
		}
		killerMode = true;
		killerActor = RE::NiPointer<RE::Actor>{ a_killer };
		SaveCamera();
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cam->cameraTarget = a_killer->GetHandle();
			cam->ForceThirdPerson();
		}
		if (imodStageDim) {
			RE::ImageSpaceModifierInstanceForm::Trigger(imodStageDim, 1.0f, nullptr);
		}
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
		currentMusicEdid = MusicAnalyzer::Get().Cue().edid.empty()
			? cfg.musicSound : MusicAnalyzer::Get().Cue().edid;
		PlayMusic(musicHandle, currentMusicEdid);
		TriggerSegment(0, nullptr);
		spdlog::info("[VictoryEncore] KILLER SHOWCASE START: killer='{}' humanoid=1 "
		             "introEnd={:.2f}s segments={} music={}",
			a_killer->GetName(), introEnd, plan.size(), currentMusicEdid);
	}

	void Showcase::TriggerSegment(std::size_t a_index, RE::PlayerCharacter* a_player)
	{
		const auto& cfg = Settings::Get();
		if (a_index >= plan.size()) {
			return;
		}
		const auto& item = plan[a_index];
		auto* performer = item.performer.get();
		if (!performer) {
			performer = killerMode ? killerActor.get() : static_cast<RE::Actor*>(a_player);
		}
		if (!performer) {
			return;
		}
		if (cfg.segmentTransitions && plan.size() > 1) {
			if (imodKillCut) {
				RE::ImageSpaceModifierInstanceForm::Stop(imodKillCut);
				RE::ImageSpaceModifierInstanceForm::Trigger(imodKillCut, 1.0f, nullptr);
			}
			if (auto* cam = RE::PlayerCamera::GetSingleton()) {
				cam->yaw += DegToRad(24.0f);
			}
		}
		performer->NotifyAnimationGraph(RE::BSFixedString(item.event.c_str()));
		if (!killerMode && cfg.useCorpseTarget && a_player) {
			if (auto victim = lastVictim.get()) {
				victim->NotifyAnimationGraph(RE::BSFixedString(item.event.c_str()));
			}
		}
		spdlog::debug("[VictoryEncore] replay segment {}/{}: {} on {}",
			a_index + 1, plan.size(), item.event, performer->GetName());
	}

	void Showcase::StartBlackout()
	{
		// Music is NOT stopped here: the single track flows through the
		// blackout into the dance section without any cut or restart.
		if (imodKillCut) {
			RE::ImageSpaceModifierInstanceForm::Stop(imodKillCut);
		}
		if (imodBlackout) {
			RE::ImageSpaceModifierInstanceForm::Trigger(imodBlackout, 1.0f, nullptr);
		}
		phase = Phase::kBlackout;
		phaseTime = 0.0f;
		spdlog::info("[VictoryEncore] blackout transition (music continuous, t={:.1f}s)", musicTimer);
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

	void Showcase::StartDance(RE::Actor* a_centerActor)
	{
		const auto& cfg = Settings::Get();
		if (imodBlackout) {
			RE::ImageSpaceModifierInstanceForm::Stop(imodBlackout);
		}
		if (imodFadeUp) {
			RE::ImageSpaceModifierInstanceForm::Trigger(imodFadeUp, 1.0f, nullptr);
		}
		if (imodStageDim) {
			RE::ImageSpaceModifierInstanceForm::Stop(imodStageDim);
			RE::ImageSpaceModifierInstanceForm::Trigger(imodStageDim, 1.0f, nullptr);
		}

		auto* center = a_centerActor;
		std::vector<RE::NiPointer<RE::Actor>> performers;
		if (killerMode) {
			auto* killer = killerActor.get();
			if (killer) {
				performers.push_back(killerActor);
				center = killer;
			}
		} else {
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (player) {
				performers.push_back(RE::NiPointer<RE::Actor>{ player });
				if (!center) {
					center = player;
				}
			}
			for (const auto& f : CollectFollowers(player)) {
				performers.push_back(f);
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
		spdlog::info("[VictoryEncore] STAGE LIGHTS UP -> DANCE at introEnd={:.2f}s "
		             "(key=0x{:X}, music t={:.2f}s/{:.2f}s, no cut, killerMode={})",
			IntroEnd(), cfg.encoreKey, musicTimer, MusicLen(), killerMode);
	}

	void Showcase::TriggerCatalogDance(RE::Actor* a_actor, int a_token)
	{
		if (!a_actor) {
			return;
		}
		if (auto* holder = static_cast<RE::IAnimationGraphManagerHolder*>(a_actor)) {
			holder->SetGraphVariableInt(RE::BSFixedString(kFNISaaMtidle), 1);
			holder->SetGraphVariableInt(RE::BSFixedString("FNISaa_mtidle_crc"), 0);
			holder->SetGraphVariableInt(RE::BSFixedString("FNISaa_crc"), 0);
		}
		a_actor->NotifyAnimationGraph(RE::BSFixedString("IdleStop"));
		a_actor->NotifyAnimationGraph(RE::BSFixedString(kFNISaaMtidle));
		spdlog::debug("[VictoryEncore] trigger catalog dance token={} actor={}",
			a_token, a_actor->GetName());
	}

	void Showcase::ClearCatalogDance(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return;
		}
		if (auto* holder = static_cast<RE::IAnimationGraphManagerHolder*>(a_actor)) {
			holder->SetGraphVariableInt(RE::BSFixedString(kFNISaaMtidle), 0);
		}
		if (!a_actor->IsDead()) {
			a_actor->NotifyAnimationGraph(RE::BSFixedString("IdleForceDefaultState"));
		}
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
		spdlog::info("[VictoryEncore] normal stop (encores={}, killerMode={})", encoreCount, killerMode);
		killerMode = false;
		killerActor.reset();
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
		if (imodBlackout) {
			RE::ImageSpaceModifierInstanceForm::Stop(imodBlackout);
		}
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
				player->NotifyAnimationGraph(RE::BSFixedString("IdleForceDefaultState"));
			}
		}
		phase = Phase::kIdle;
		plan.clear();
		planIndex = 0;
		encoreRequested = false;
		killerMode = false;
		killerActor.reset();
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
		if (killerMode || activeDanceToken != 0 || !cfg.danceEvent.empty()) {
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

	void Showcase::UpdateMontage(float a_delta, RE::PlayerCharacter* a_player)
	{
		const auto& cfg = Settings::Get();
		phaseTime += a_delta;
		montageTime += a_delta;
		musicTimer += a_delta;

		const float montageTarget = std::max(0.0f, IntroEnd() - kBlackoutDuration);
		if (montageTime >= montageTarget) {
			StartBlackout();
			return;
		}
		if (!plan.empty() && segmentDuration > 0.0f) {
			const auto next = static_cast<std::size_t>(montageTime / segmentDuration);
			while (planIndex < next && planIndex < plan.size()) {
				++planIndex;
				if (planIndex < plan.size()) {
					TriggerSegment(planIndex, a_player);
				}
			}
			segmentTimer = montageTime - static_cast<float>(planIndex) * segmentDuration;
		}
	}

	void Showcase::UpdateDance(float a_delta, RE::Actor* a_centerActor)
	{
		const auto& cfg = Settings::Get();
		phaseTime += a_delta;
		musicTimer += a_delta;
		ApplyProceduralDance(a_centerActor);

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

	void Showcase::ApplyCamera(float a_delta)
	{
		const auto& cfg = Settings::Get();
		if (phase != Phase::kMontage && phase != Phase::kDance) {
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
	}

	void Showcase::TickPhase(float a_delta, RE::Actor* a_centerActor)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		switch (phase) {
		case Phase::kMontage:
			UpdateMontage(a_delta, player);
			break;
		case Phase::kBlackout:
			phaseTime += a_delta;
			musicTimer += a_delta;
			if (phaseTime >= kBlackoutDuration) {
				StartDance(a_centerActor);
			}
			break;
		case Phase::kDance:
			UpdateDance(a_delta, a_centerActor);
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
			// Player-death killer showcase must still advance through montage,
			// blackout and dance while the player is dead.
			if (killerMode && phase != Phase::kIdle) {
				TickPhase(a_delta, killerActor.get());
			} else if (phase != Phase::kIdle) {
				Abort();
			}
			return;
		}

		if (!cfg.enabled) {
			if (phase != Phase::kIdle) {
				Abort();
			}
			return;
		}

		if (player->IsInCombat() && phase != Phase::kIdle && !killerMode) {
			Abort();
		}

		const bool inCombat = player->IsInCombat();
		if (inCombat) {
			if (!wasInCombat) {
				BeginEncounter(player);
				victoryArmed = true;
			}
			combatEndTimer = 0.0f;
		} else if (victoryArmed && phase == Phase::kIdle) {
			TrackDeaths(player);
			combatEndTimer += a_delta;
			const bool cleared = roster.empty() && !player->GetActorRuntimeData().currentCombatTarget.get();
			if (cleared && combatEndTimer >= cfg.victoryDelay && killCount >= cfg.minKills) {
				StartShowcase(player);
			} else if (combatEndTimer > 30.0f) {
				victoryArmed = false;
				spdlog::debug("[VictoryEncore] victory window expired");
			}
		}
		wasInCombat = inCombat;
		TickPhase(a_delta, player);
	}

	void Showcase::OnCameraUpdate(float a_delta)
	{
		ApplyCamera(a_delta);
	}
}
