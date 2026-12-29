#include "PCH.h"

#include "Showcase.h"
#include "Platform.h"
#include "DanceLibrary.h"
#include "MusicAnalyzer.h"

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

	// Vanilla Skyrim.esm IMAD for fades (also used as fallback).
	constexpr RE::FormID kVanillaFadeToBlack = 0xF756D;
	constexpr RE::FormID kVanillaFadeUp = 0xF756E;

	constexpr std::size_t kMaxCaptured = 64;
	constexpr float kBlackoutDuration = 0.55f;
	constexpr const char* kDanceTokenGlobal = "VE_DanceToken";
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
			if (a_event && a_event->holder &&
				a_event->holder == RE::PlayerCharacter::GetSingleton()) {
				Showcase::Get().RecordKillmove(a_event->tag.c_str());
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

		if (!imodBlackout) {
			imodBlackout = RE::TESForm::LookupByID<RE::TESImageSpaceModifier>(kVanillaFadeToBlack);
		}
		if (!imodFadeUp) {
			imodFadeUp = RE::TESForm::LookupByID<RE::TESImageSpaceModifier>(kVanillaFadeUp);
		}

		danceTokenGlobal = RE::TESForm::LookupByEditorID<RE::TESGlobal>(kDanceTokenGlobal);

		if (!sink) {
			sink = new AnimEventSink();
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				player->AddAnimationGraphEventSink(sink);
			}
		}
		spdlog::info("[VictoryEncore] forms: blackout={} fadeUp={} stageDim={} killCut={} "
		             "lights={}/{}/{} danceTokenGlobal={}",
			imodBlackout != nullptr, imodFadeUp != nullptr, imodStageDim != nullptr,
			imodKillCut != nullptr, stageLightBases[0] != nullptr,
			stageLightBases[1] != nullptr, stageLightBases[2] != nullptr,
			danceTokenGlobal != nullptr);
	}

	void Showcase::Initialize()
	{
		Settings::Get().Load();
		MusicAnalyzer::Get().Analyze(Settings::Get().musicFile, Settings::Get());
		LoadKillmoveTable();
		DanceLibrary::Get().Load();
		ResolveForms();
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
		plan.clear();
		planIndex = 0;
		encoreRequested = false;
		encoreCount = 0;
		hotkeyDownPrev = false;
		activeDanceToken = 0;
		lastDanceToken = 0;
		danceCatalogCursor = 0;
		if (danceTokenGlobal) {
			danceTokenGlobal->value = 0.0f;
		}
	}

	bool Showcase::IsKillmoveEvent(const char* a_event) const
	{
		if (!a_event || !*a_event) {
			return false;
		}
		const std::string low = Lower(a_event);
		if (low.find("killmove") != std::string::npos ||
			low.find("killingblow") != std::string::npos ||
			low.find("decapitat") != std::string::npos) {
			return true;
		}
		return knownKillmoves.contains(low);
	}

	void Showcase::RecordKillmove(const char* a_event)
	{
		if (!Settings::Get().enabled || phase != Phase::kIdle) {
			return;
		}
		if (!IsKillmoveEvent(a_event)) {
			return;
		}
		std::string name(a_event);
		if (!captured.empty() && captured.back() == name) {
			return;
		}
		if (captured.size() >= kMaxCaptured) {
			captured.erase(captured.begin());
		}
		captured.push_back(std::move(name));
		spdlog::info("[VictoryEncore] captured killmove event: {}", a_event);
	}

	void Showcase::BeginEncounter(RE::PlayerCharacter* a_player)
	{
		captured.clear();
		roster.clear();
		killCount = 0;
		lastVictim.reset();

		auto* processLists = RE::ProcessLists::GetSingleton();
		if (processLists) {
			const auto sqRadius = Settings::Get().enemySearchRadius * Settings::Get().enemySearchRadius;
			const auto playerPos = a_player->GetPosition();
			for (auto& handle : processLists->highActorHandles) {
				auto actor = handle.get();
				if (!actor || actor.get() == a_player || actor->IsDead()) {
					continue;
				}
				if (actor->GetPosition().GetSquaredDistance(playerPos) > sqRadius) {
					continue;
				}
				if (!actor->IsHostileToActor(a_player)) {
					continue;
				}
				roster.push_back(handle);
				if (sink) {
					actor->AddAnimationGraphEventSink(sink);
				}
			}
		}
		spdlog::debug("[VictoryEncore] encounter started, roster={}", roster.size());
	}

	void Showcase::TrackDeaths(RE::PlayerCharacter* a_player)
	{
		for (auto it = roster.begin(); it != roster.end();) {
			auto actor = it->get();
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
			// Actors that left the area no longer count as live combatants.
			const auto sqRadius = Settings::Get().enemySearchRadius * Settings::Get().enemySearchRadius;
			if (actor->GetPosition().GetSquaredDistance(a_player->GetPosition()) > sqRadius * 4.0f) {
				it = roster.erase(it);
				continue;
			}
			++it;
		}
	}

	void Showcase::StartShowcase(RE::PlayerCharacter* a_player)
	{
		const auto& cfg = Settings::Get();
		if (!cfg.enabled) {
			return;
		}

		// Build the replay list from captured killmove animations, repeating it
		// until the montage covers the detected intro. Music is ONE continuous
		// track that starts here and is never cut at blackout/dance.
		const float introEnd = IntroEnd();
		const float montageTarget = std::max(0.0f, introEnd - kBlackoutDuration);
		std::vector<std::string> source = captured;
		if (source.empty()) {
			// Fallback to a handful of VioLens events so the montage is never empty.
			for (const auto& candidate : { "pa_KillMoveDualWieldA", "pa_KillMoveCurbStomp",
			                               "pa_KillMoveC", "pa_KillingBlow" }) {
				if (knownKillmoves.contains(Lower(candidate))) {
					source.emplace_back(candidate);
				}
			}
			if (source.empty()) {
				source.emplace_back("pa_KillMove");
			}
			spdlog::info("[VictoryEncore] no killmove captured, using fallback animation events");
		}

		plan.clear();
		float total = 0.0f;
		std::size_t idx = 0;
		do {
			plan.push_back(source[idx % source.size()]);
			total += cfg.killSegmentDuration;
			++idx;
		} while (total < montageTarget && plan.size() < 64);
		planIndex = 0;
		segmentTimer = cfg.killSegmentDuration;
		phase = Phase::kMontage;
		phaseTime = 0.0f;
		montageTime = 0.0f;
		musicTimer = 0.0f;
		encoreRequested = false;
		encoreCount = 0;
		lastEncoreKeyTime = -100.0f;
		victoryArmed = false;
		combatEndTimer = 0.0f;

		SaveCamera();
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cam->ForceThirdPerson();
		}
		if (imodStageDim) {
			RE::ImageSpaceModifierInstanceForm::Trigger(imodStageDim, 1.0f, nullptr);
		}
		PlayMusic(musicHandle, cfg.musicSound);
		TriggerSegment(0, a_player);

		spdlog::info("[VictoryEncore] SHOWCASE START: kills={} captured={} introEnd={:.2f}s "
		             "montage={:.2f}s segments={} music={} (autoIntro={})",
			killCount, captured.size(), introEnd, montageTarget, plan.size(),
			cfg.musicSound, cfg.autoDetectIntro && MusicAnalyzer::Get().Cue().detected);
	}

	void Showcase::TriggerSegment(std::size_t a_index, RE::PlayerCharacter* a_player)
	{
		const auto& cfg = Settings::Get();
		if (a_index >= plan.size() || !a_player) {
			return;
		}
		const std::string& event = plan[a_index];
		if (cfg.segmentTransitions && plan.size() > 1) {
			if (imodKillCut) {
				RE::ImageSpaceModifierInstanceForm::Stop(imodKillCut);
				RE::ImageSpaceModifierInstanceForm::Trigger(imodKillCut, 1.0f, nullptr);
			}
			// Quick whip of the camera at each cut.
			if (auto* cam = RE::PlayerCamera::GetSingleton()) {
				cam->yaw += DegToRad(24.0f);
			}
		}
		a_player->NotifyAnimationGraph(RE::BSFixedString(event.c_str()));
		if (cfg.useCorpseTarget) {
			if (auto victim = lastVictim.get()) {
				victim->NotifyAnimationGraph(RE::BSFixedString(event.c_str()));
			}
		}
		spdlog::debug("[VictoryEncore] replay segment {}/{}: {}", a_index + 1, plan.size(), event);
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

	void Showcase::SpawnStageLights(RE::PlayerCharacter* a_player)
	{
		ClearStageLights();
		if (!a_player) {
			return;
		}
		const auto pos = a_player->GetPosition();
		const auto angle = a_player->GetAngle();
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
			auto ref = a_player->PlaceObjectAtMe(base, false);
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

	void Showcase::StartDance(RE::PlayerCharacter* a_player)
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
		SpawnStageLights(a_player);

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
				TriggerCatalogDance(a_player, entry->token);
				spdlog::info("[VictoryEncore] random catalog dance: token={} '{}' ({:.1f}s, {})",
					entry->token, entry->title, entry->duration, entry->submod);
			}
		} else if (!cfg.danceEvent.empty()) {
			a_player->NotifyAnimationGraph(RE::BSFixedString(cfg.danceEvent.c_str()));
		}
		spdlog::info("[VictoryEncore] STAGE LIGHTS UP -> DANCE at introEnd={:.2f}s "
		             "(key=0x{:X}, music t={:.2f}s/{:.2f}s, no cut)",
			IntroEnd(), cfg.encoreKey, musicTimer, MusicLen());
	}

	void Showcase::TriggerCatalogDance(RE::PlayerCharacter* a_player, int a_token)
	{
		if (!a_player) {
			return;
		}
		// OAR submods are gated by GLOB VE_DanceToken == token. Force the
		// FNISaa_mtidle graph variable so behavior selects the mt_idle clip,
		// where OAR swaps in the ported HKX.
		if (auto* holder = static_cast<RE::IAnimationGraphManagerHolder*>(a_player)) {
			holder->SetGraphVariableInt(RE::BSFixedString(kFNISaaMtidle), 1);
			holder->SetGraphVariableInt(RE::BSFixedString("FNISaa_mtidle_crc"), 0);
			holder->SetGraphVariableInt(RE::BSFixedString("FNISaa_crc"), 0);
		}
		a_player->NotifyAnimationGraph(RE::BSFixedString("IdleStop"));
		a_player->NotifyAnimationGraph(RE::BSFixedString(kFNISaaMtidle));
		spdlog::debug("[VictoryEncore] trigger catalog dance token={}", a_token);
	}

	void Showcase::ClearCatalogDance(RE::PlayerCharacter* a_player)
	{
		activeDanceToken = 0;
		if (danceTokenGlobal) {
			danceTokenGlobal->value = 0.0f;
		}
		if (a_player) {
			if (auto* holder = static_cast<RE::IAnimationGraphManagerHolder*>(a_player)) {
				holder->SetGraphVariableInt(RE::BSFixedString(kFNISaaMtidle), 0);
			}
		}
	}

	void Showcase::StartFadeOut()
	{
		phase = Phase::kFadeOut;
		phaseTime = 0.0f;
		StopMusic(musicHandle);
		ClearStageLights();
		RestoreBones();
		ClearCatalogDance(RE::PlayerCharacter::GetSingleton());
		if (imodStageDim) {
			RE::ImageSpaceModifierInstanceForm::Stop(imodStageDim);
		}
		if (imodFadeUp) {
			RE::ImageSpaceModifierInstanceForm::Stop(imodFadeUp);
		}
		if (auto* player = RE::PlayerCharacter::GetSingleton()) {
			player->NotifyAnimationGraph(RE::BSFixedString("IdleForceDefaultState"));
		}
		RestoreCamera();
		spdlog::info("[VictoryEncore] normal stop (encores={})", encoreCount);
	}

	void Showcase::Abort()
	{
		StopMusic(musicHandle);
		ClearStageLights();
		RestoreBones();
		ClearCatalogDance(RE::PlayerCharacter::GetSingleton());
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
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				player->NotifyAnimationGraph(RE::BSFixedString("IdleForceDefaultState"));
			}
		}
		phase = Phase::kIdle;
		plan.clear();
		planIndex = 0;
		encoreRequested = false;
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
		}
	}

	void Showcase::RestoreCamera()
	{
		if (!cameraSaved) {
			return;
		}
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cam->worldFOV = savedWorldFOV;
			if (savedFirstPerson) {
				cam->ForceFirstPerson();
			}
		}
		cameraSaved = false;
	}

	void Showcase::ApplyProceduralDance(RE::PlayerCharacter* a_player)
	{
		const auto& cfg = Settings::Get();
		if (activeDanceToken != 0 || !cfg.danceEvent.empty()) {
			return; // ported OAR dance or external behavior event drives the dance
		}
		auto* node3d = a_player ? a_player->Get3D(false) : nullptr;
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
			spdlog::debug("[VictoryEncore] procedural dance bones: {}", savedBones.size());
		}

		// Two beats per side-step, quarter-note bounce, eighth-note hip sway.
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
			case 0: // COM: vertical bounce + lateral sway + hip twist
				tr.z += bounce * intensity;
				tr.x += sway * intensity;
				rot = RotateEuler(rot, 0.0f, 0.0f, twist);
				break;
			case 1: // lower spine: counter twist
				rot = RotateEuler(rot, nod * 0.25f, 0.0f, -twist * 0.6f);
				break;
			case 2: // upper spine: open to the beat
				rot = RotateEuler(rot, 0.0f, 0.0f, twist * 0.8f);
				break;
			case 3: // head: nod
				rot = RotateEuler(rot, nod, 0.0f, 0.0f);
				break;
			case 4: // left arm swing
			case 5: // right arm swing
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
		segmentTimer += a_delta;

		const float montageTarget = std::max(0.0f, IntroEnd() - kBlackoutDuration);
		if (montageTime >= montageTarget) {
			StartBlackout();
			return;
		}
		if (segmentTimer >= cfg.killSegmentDuration) {
			segmentTimer -= cfg.killSegmentDuration;
			++planIndex;
			if (planIndex >= plan.size()) {
				planIndex = 0; // repeat captured killmoves until the intro ends
			}
			TriggerSegment(planIndex, a_player);
		}
	}

	void Showcase::UpdateDance(float a_delta, RE::PlayerCharacter* a_player)
	{
		const auto& cfg = Settings::Get();
		phaseTime += a_delta;
		musicTimer += a_delta;
		ApplyProceduralDance(a_player);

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
				// Encore: loop the SAME single track from the top and keep
				// dancing, without ending the show or slicing the audio.
				musicTimer = 0.0f;
				PlayMusic(musicHandle, cfg.musicSound);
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

		// Beat envelope: sharp attack on each beat, exponential decay.
		const float beatPos = std::fmod(clock * BeatBPM() / 60.0f, 1.0f);
		const float beatPulse = std::exp(-beatPos * 6.0f);

		// 1) Subtle beat-synced screen/view shake.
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

		// 2) Push-pull lens (dolly zoom): camera distance and FOV move in
		// opposite directions so the subject holds size while the world warps.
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

		// 3) Showcase orbit around the player.
		if (cfg.cameraOrbitSpeed > 0.001f) {
			float speed = cfg.cameraOrbitSpeed;
			if (phase == Phase::kMontage && segmentTimer < 0.25f) {
				speed *= 2.5f; // whip on transition cut
			}
			const float angle = DegToRad(speed * a_delta);
			tps->translation = RotateZVec(tps->translation, angle);
			tps->rotation = RotateQuatZ(tps->rotation, angle);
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
			if (phase != Phase::kIdle) {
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

		// Abort the show if a new fight starts.
		if (player->IsInCombat() && phase != Phase::kIdle) {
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

		switch (phase) {
		case Phase::kMontage:
			UpdateMontage(a_delta, player);
			break;
		case Phase::kBlackout:
			phaseTime += a_delta;
			musicTimer += a_delta;
			if (phaseTime >= kBlackoutDuration) {
				StartDance(player);
			}
			break;
		case Phase::kDance:
			UpdateDance(a_delta, player);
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

	void Showcase::OnCameraUpdate(float a_delta)
	{
		ApplyCamera(a_delta);
	}
}
