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
	constexpr const char* kDanceStudioPlugin = "DanceStudioData.esl";

	constexpr RE::FormID kLocalStageKey = 0x006;
	constexpr RE::FormID kLocalStageRim = 0x007;
	constexpr RE::FormID kLocalStageFill = 0x008;
	// LDA / Let's Dance Again playback selector (DanceStudioData.esl).
	constexpr RE::FormID kLdaSelectedSong = 0x800;
	constexpr RE::FormID kLdaParticipants = 0x802;

	constexpr std::size_t kMaxCaptured = 64;
	constexpr const char* kDanceTokenGlobal = "DanceStudioSelectedSong";
	constexpr const char* kStagePerformerFaction = "DanceStudioParticipants";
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

	RE::NiMatrix3 RotateEuler(const RE::NiMatrix3& a_base, float a_x, float a_y, float a_z)
	{
		RE::NiMatrix3 delta;
		delta.SetEulerAnglesXYZ(a_x, a_y, a_z);
		return a_base * delta;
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
		stageLightBases[0] = LookupLocal<RE::TESObjectLIGH>(kLocalStageKey);
		stageLightBases[1] = LookupLocal<RE::TESObjectLIGH>(kLocalStageRim);
		stageLightBases[2] = LookupLocal<RE::TESObjectLIGH>(kLocalStageFill);
		// Drive LDA's stock OAR conditions (DanceStudioData.esl 0x800 / 0x802)
		// instead of generating a competing OAR dance pack.
		auto* dh = RE::TESDataHandler::GetSingleton();
		danceTokenGlobal = dh ? dh->LookupForm<RE::TESGlobal>(kLdaSelectedSong, kDanceStudioPlugin) : nullptr;
		stagePerformerFaction = dh ? dh->LookupForm<RE::TESFaction>(kLdaParticipants, kDanceStudioPlugin) : nullptr;
		if (!danceTokenGlobal) {
			danceTokenGlobal = RE::TESForm::LookupByEditorID<RE::TESGlobal>(kDanceTokenGlobal);
		}
		if (!stagePerformerFaction) {
			stagePerformerFaction = RE::TESForm::LookupByEditorID<RE::TESFaction>(kStagePerformerFaction);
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
		spdlog::info("[VictoryEncore] forms: lights={}/{}/{} danceTokenGlobal={} "
		             "performerFaction={} followerFaction={} humanoidKw={}",
			stageLightBases[0] != nullptr, stageLightBases[1] != nullptr,
			stageLightBases[2] != nullptr, danceTokenGlobal != nullptr,
			stagePerformerFaction != nullptr, currentFollowerFaction != nullptr,
			humanoidKeyword != nullptr);
	}

	void Showcase::Initialize()
	{
		Settings::Get().Load();
		MusicCatalog::Get().Refresh(Settings::Get());
		LoadKillmoveTable();
		DanceLibrary::Get().Load();
		ResolveForms();
	}

	void Showcase::OnSettingsChanged()
	{
		const auto& cfg = Settings::Get();
		ResolveForms();
		spdlog::info("[VictoryEncore] live settings applied: player={} follower={} npc={} "
		             "addPartners={} partners={} lang={}",
			cfg.playerVictory, cfg.followerVictory, cfg.npcVictory,
			cfg.addPartners, cfg.dancePartners.size(), cfg.menuLanguage);
	}

	float Showcase::IntroEnd() const
	{
		// Always audio-derived. No timer, no fallback seconds.
		return MusicAnalyzer::Get().Cue().introEnd;
	}

	float Showcase::MusicLen() const
	{
		return MusicAnalyzer::Get().Cue().duration;
	}

	float Showcase::BeatBPM() const
	{
		const auto& cue = MusicAnalyzer::Get().Cue();
		return cue.detected ? cue.bpm : Settings::Get().bpm;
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
		activeSection = MusicSectionType::kIntro;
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
		item.timestamp = clock;
		item.holder = RE::NiPointer<RE::Actor>{ a_performer };
		RE::Actor* attacker = a_performer;
		if (finisher && (a_performer->IsDead() || a_performer->IsDying())) {
			if (auto* killer = a_performer->GetKiller()) {
				attacker = killer;
			}
		}
		item.performer = RE::NiPointer<RE::Actor>{ attacker };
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
		// Only active party followers near the player; never the whole NPC pool.
		constexpr float kFollowerRadius = 3000.0f;
		const float sqRadius = kFollowerRadius * kFollowerRadius;
		for (auto& handle : processLists->highActorHandles) {
			auto ptr = handle.get();
			auto* actor = ptr.get();
			if (!actor || actor == player || actor->IsDead() || actor->IsDisabled()) {
				continue;
			}
			const bool inParty = actor->IsPlayerTeammate() ||
				(currentFollowerFaction && actor->IsInFaction(currentFollowerFaction));
			if (!inParty) {
				continue;
			}
			if (actor->IsHostileToActor(player)) {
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
		const float montageTarget = std::max(0.0f, a_introEnd);
		plan.clear();
		segmentTimes.clear();
		segmentDuration = std::max(0.4f, cfg.killSegmentDuration);
		if (montageTarget <= 0.01f || captured.empty()) {
			spdlog::info("[VictoryEncore] no captured combat action; intro will show beat camera only");
			return;
		}

		std::vector<CapturedAction> finishers;
		std::vector<CapturedAction> attacks;
		for (const auto& c : captured) {
			(c.finisher ? finishers : attacks).push_back(c);
		}
		std::vector<CapturedAction> ordered;
		if (!cfg.finisherPriority || finishers.empty()) {
			ordered = captured;
		} else {
			// Distribute finishers across the intro; the last triggered finisher
			// always lands right before the verse / dance cue.
			std::size_t a = 0;
			for (std::size_t f = 0; f < finishers.size(); ++f) {
				const std::size_t remaining = attacks.size() - a;
				const std::size_t groupsLeft = finishers.size() - f;
				const std::size_t quota = groupsLeft == 1 ? remaining : remaining / groupsLeft;
				for (std::size_t k = 0; k < quota; ++k) {
					ordered.push_back(attacks[a++]);
				}
				ordered.push_back(finishers[f]);
			}
			while (a < attacks.size()) {
				ordered.push_back(attacks[a++]);
			}
		}
		if (ordered.size() > kMaxCaptured) {
			ordered.erase(ordered.begin(), ordered.end() - kMaxCaptured);
		}

		// Give finisher replays extra room so the killmove animation completes.
		std::vector<float> weights;
		float totalWeight = 0.0f;
		for (const auto& c : ordered) {
			const float w = c.finisher ? 1.6f : 1.0f;
			weights.push_back(w);
			totalWeight += w;
		}
		segmentTimes.reserve(ordered.size());
		float cursor = 0.0f;
		for (float w : weights) {
			segmentTimes.push_back(cursor);
			cursor += montageTarget * w / totalWeight;
		}
		plan = std::move(ordered);
		segmentDuration = montageTarget / static_cast<float>(plan.size());
		spdlog::info("[VictoryEncore] intro montage plan: {:.2f}s / {} segments, "
		             "finishers={} climaxFinisher={}",
			montageTarget, plan.size(), finishers.size(),
			!plan.empty() && plan.back().finisher);
	}

	void Showcase::StartShowcase(RE::Actor* a_winner, bool a_npcMode)
	{
		const auto& cfg = Settings::Get();
		if (!a_winner || a_winner->IsDead()) {
			return;
		}
		// Pick one playable track from the VictoryEncore music folder; its analyzed
		// structure sets the intro replay length and the exact verse / dance cue.
		const auto* track = MusicCatalog::Get().PickRandomPlayable();
		if (!track || !MusicAnalyzer::Get().Cue().detected ||
			MusicAnalyzer::Get().Cue().introEnd <= 0.5f) {
			spdlog::error("[VictoryEncore] no playable music with a detected intro/verse structure; skipping showcase");
			return;
		}
		MusicCatalog::Get().Select(track->name);

		StopPreview();
		RestoreCamera();
		winner = RE::NiPointer<RE::Actor>{ a_winner };
		npcMode = a_npcMode;

		const float introEnd = IntroEnd();
		BuildMontagePlan(introEnd);
		planIndex = 0;
		segmentTimer = 0.0f;
		activeSection = MusicSectionType::kIntro;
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
		danceReapplyLeft = 0;

		currentMusicEdid = track->edid;
		PlayMusic(musicHandle, currentMusicEdid);
		TriggerSegment(0);

		const auto& cue = MusicAnalyzer::Get().Cue();
		spdlog::info("[VictoryEncore] SHOWCASE START: winner='{}' npcMode={} kills={} "
		             "music='{}' introEnd={:.2f}s duration={:.2f}s segments={} "
		             "verse={:.2f}s chorus={:.2f}s interlude={:.2f}s outro={:.2f}s sections={}",
			a_winner->GetName(), npcMode, killCount, track->name,
			introEnd, MusicLen(), plan.size(), cue.verseStart, cue.chorusStart,
			cue.interludeStart, cue.outroStart, cue.sections.size());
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
		// Killmove ENAM events fire on the victim's graph; replay on the exact
		// actor whose graph emitted them, never twice on attacker + victim.
		auto* target = item.holder.get();
		if (!target) {
			target = item.performer.get();
		}
		if (!target && !npcMode && cfg.useCorpseTarget) {
			target = lastVictim.get();
		}
		if (!target) {
			target = winner.get();
		}
		if (!target) {
			return;
		}
		target->NotifyAnimationGraph(RE::BSFixedString(item.event.c_str()));
		spdlog::debug("[VictoryEncore] replay segment {}/{}: {}{} on {} (attacker={})",
			a_index + 1, plan.size(), item.finisher ? "[finisher] " : "[attack] ",
			item.event, target->GetName(),
			item.performer.get() ? item.performer.get()->GetName() : "?");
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

		// Verse begins: bring the camera back to the winner once, then let
		// LDA:R / third-person camera mods keep ownership.
		ReturnCameraToWinner(center);
		activeSection = MusicAnalyzer::Get().Cue().SectionAt(musicTimer);

		// No blackout / no IMAD. Goroshi LDA dances play via FNIS animation events.
		std::vector<RE::NiPointer<RE::Actor>> performers;
		performers.push_back(RE::NiPointer<RE::Actor>{ center });
		if (!npcMode && cfg.addPartners && !cfg.dancePartners.empty()) {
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
				for (const auto& handle : performers) {
					if (auto* actor = handle.get()) {
						TriggerCatalogDance(actor, entry->token);
					}
				}
				spdlog::info("[VictoryEncore] random catalog dance: token={} '{}' performers={}",
					entry->token, entry->title, performers.size());
			}
		} else {
			for (const auto& handle : performers) {
				if (auto* actor = handle.get()) {
					actor->NotifyAnimationGraph(RE::BSFixedString(cfg.danceEvent.c_str()));
				}
			}
		}
		spdlog::info("[VictoryEncore] DANCE ON VERSE CUE at {:.2f}s (music t={:.2f}/{:.2f}, "
		             "section={}, winner='{}', cameraReturned={})",
			IntroEnd(), musicTimer, MusicLen(), MusicSectionName(activeSection),
			center->GetName(), cameraOwned);
	}

	void Showcase::TriggerCatalogDance(RE::Actor* a_actor, int a_token)
	{
		if (!a_actor || a_actor->IsDead()) {
			return;
		}
		// Goroshi "Let's Dance Again" stock FNIS behavior: each dance is a direct
		// animation graph event (lda001..lda208). The DLL only selects and fires it.
		const auto* entry = DanceLibrary::Get().ByToken(a_token);
		if (!entry || entry->event.empty()) {
			spdlog::warn("[VictoryEncore] dance event for token {} not found", a_token);
			return;
		}
		a_actor->NotifyAnimationGraph(RE::BSFixedString(entry->event.c_str()));
		danceReapplyTimer = 0.0f;
		danceReapplyLeft = 3;
		spdlog::info("[VictoryEncore] trigger LDA dance '{}' ({}) actor={}",
			entry->event, entry->title, a_actor->GetName());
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
		danceReapplyLeft = 0;
		ClearStagePerformers();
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
		danceReapplyLeft = 0;
		ClearStagePerformers();
		RestoreCamera();
		if (phase != Phase::kIdle) {
			if (auto* player = RE::PlayerCharacter::GetSingleton(); player && !player->IsDead()) {
				player->NotifyAnimationGraph(RE::BSFixedString(kDanceResetEvent));
			}
		}
		phase = Phase::kIdle;
		plan.clear();
		segmentTimes.clear();
		planIndex = 0;
		activeSection = MusicSectionType::kIntro;
		encoreRequested = false;
		winner.reset();
		npcMode = false;
	}

	void Showcase::PreviewDance(int a_token)
	{
		if (previewMode && previewToken == a_token) {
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
		if (previewMode) {
			StopPreview();
		}
		if (phase != Phase::kIdle) {
			Abort();
		}
		ResolveForms();
		previewMode = true;
		previewToken = a_token;
		activeDanceToken = a_token;
		winner = RE::NiPointer<RE::Actor>{ player };
		AddStagePerformers({ RE::NiPointer<RE::Actor>{ player } });
		SpawnStageLights(player);
		TriggerCatalogDance(player, a_token);
		const std::string edid = currentMusicEdid.empty()
			? Settings::Get().musicSound : currentMusicEdid;
		PlayMusic(musicHandle, edid);
		spdlog::info("[VictoryEncore] DANCE PREVIEW: '{}' ({}) '{}'",
			entry->event, entry->title, edid);
	}

	void Showcase::StopPreview()
	{
		if (!previewMode) {
			return;
		}
		previewMode = false;
		previewToken = 0;
		activeDanceToken = 0;
		danceReapplyLeft = 0;
		StopMusic(musicHandle);
		ClearStageLights();
		ClearStagePerformers();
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

		void Showcase::ApplyProceduralDance(RE::Actor* a_centerActor)
	{
		const auto& cfg = Settings::Get();
		if (npcMode || activeDanceToken != 0 || !cfg.danceEvent.empty()) {
			return;  // OAR dance drives the animation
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
		phaseTime += a_delta;
		montageTime += a_delta;
		musicTimer += a_delta;

		if (montageTime >= IntroEnd()) {
			StartDance();
			return;
		}
		if (!plan.empty() && segmentTimes.size() == plan.size()) {
			while (planIndex + 1 < plan.size() &&
				montageTime >= segmentTimes[planIndex + 1]) {
				++planIndex;
				TriggerSegment(planIndex);
			}
			segmentTimer = montageTime - segmentTimes[planIndex];
		}
	}

	void Showcase::OnSectionChanged(MusicSectionType a_section)
	{
		const auto& cfg = Settings::Get();
		spdlog::info("[VictoryEncore] music section -> {} at {:.2f}s",
			MusicSectionName(a_section), musicTimer);
		if (a_section == MusicSectionType::kChorus && cfg.chorusHighlight) {
			if (auto* center = winner.get()) {
				SpawnStageLights(center);
			}
		} else if (a_section == MusicSectionType::kOutro) {
			// Let the current dance finish instead of restarting the loop.
			danceReapplyLeft = 0;
		}
		activeSection = a_section;
	}

	void Showcase::UpdateDance(float a_delta)
	{
		const auto& cfg = Settings::Get();
		phaseTime += a_delta;
		musicTimer += a_delta;
		ApplyProceduralDance(winner.get());

		const auto section = MusicAnalyzer::Get().Cue().SectionAt(musicTimer);
		if (section != activeSection) {
			OnSectionChanged(section);
		}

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
				activeSection = MusicSectionType::kVerse;
				if (const auto* entry = DanceLibrary::Get().ByToken(activeDanceToken)) {
					for (const auto& handle : stagePerformers) {
						if (auto* actor = handle.get(); actor && !actor->IsDead()) {
							actor->NotifyAnimationGraph(RE::BSFixedString(entry->event.c_str()));
						}
					}
				}
				++encoreCount;
				spdlog::info("[VictoryEncore] ENCORE #{}: continuing dance + music", encoreCount);
			} else {
				StartFadeOut();
			}
		}
	}

	void Showcase::ReturnCameraToWinner(RE::Actor* a_center)
	{
		if (!Settings::Get().returnCameraOnVerse || !a_center) {
			return;
		}
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!cam) {
			return;
		}
		if (!cameraSaved) {
			cameraSaved = true;
			savedFirstPerson = cam->IsInFirstPerson();
			savedWorldFOV = cam->worldFOV;
			savedCameraTarget = cam->cameraTarget;
		}
		cam->cameraTarget = a_center->GetHandle();
		cam->ForceThirdPerson();
		cameraOwned = true;
		spdlog::info("[VictoryEncore] camera returned to winner '{}' at verse start",
			a_center->GetName());
	}

	void Showcase::RestoreCamera()
	{
		if (!cameraOwned || !cameraSaved) {
			cameraOwned = false;
			cameraSaved = false;
			return;
		}
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cam->worldFOV = savedWorldFOV;
			cam->cameraTarget = savedCameraTarget;
			if (savedFirstPerson) {
				cam->ForceFirstPerson();
			}
		}
		cameraOwned = false;
		cameraSaved = false;
	}

	void Showcase::TickPhase(float a_delta, RE::Actor* a_centerActor)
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
			if (phaseTime >= 0.65f) {
				phase = Phase::kIdle;
			}
			break;
		case Phase::kIdle:
			break;
		}
		(void)a_centerActor;

		// Re-send the FNIS dance event a few times right after starting so a
		// busy animation graph picks up the selected ldaNNN clip reliably.
		if ((phase == Phase::kDance || previewMode) && danceReapplyLeft > 0) {
			danceReapplyTimer += a_delta;
			if (danceReapplyTimer >= 0.40f) {
				danceReapplyTimer = 0.0f;
				--danceReapplyLeft;
				const auto* entry = DanceLibrary::Get().ByToken(activeDanceToken);
				if (entry && !entry->event.empty()) {
					for (const auto& handle : stagePerformers) {
						if (auto* actor = handle.get(); actor && !actor->IsDead()) {
							actor->NotifyAnimationGraph(RE::BSFixedString(entry->event.c_str()));
						}
					}
				}
			}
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
			TickPhase(a_delta, player);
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

	void Showcase::OnCameraUpdate(float)
	{
		ProtectCamera();
	}

	void Showcase::ProtectCamera()
	{
		// Minimal ground-clip guard for third person. Only nudges the camera when
		// it is pushed into the floor or too close to the player (IC zoom -0.20 etc).
		// Never touches cameraTarget, FOV, yaw or rotation so other camera mods keep ownership.
		auto* cam = RE::PlayerCamera::GetSingleton();
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!cam || !player || player->IsDead()) {
			return;
		}
		auto* state = cam->currentState.get();
		if (!state || state->id != RE::CameraState::kThirdPerson) {
			return;
		}
		auto* tps = static_cast<RE::ThirdPersonState*>(state);
		const auto base = player->GetPosition();
		const RE::NiPoint3 focus{ base.x, base.y, base.z + 105.0f };
		RE::NiPoint3 camPos = focus + tps->translation;

		constexpr float kMinHeightAboveFeet = 62.0f;
		constexpr float kMinDistance = 125.0f;
		bool fixed = false;

		if (camPos.z < base.z + kMinHeightAboveFeet) {
			camPos.z = base.z + kMinHeightAboveFeet;
			fixed = true;
		}
		const float dist = focus.GetDistance(camPos);
		if (dist < kMinDistance) {
			RE::NiPoint3 dir = camPos - focus;
			if (dir.Length() < 1e-3f) {
				dir = RE::NiPoint3{ -kMinDistance, 0.0f, 30.0f };
			} else {
				dir = dir * (kMinDistance / dist);
			}
			camPos = focus + dir;
			fixed = true;
		}
		if (fixed) {
			tps->translation = camPos - focus;
		}
	}

}
