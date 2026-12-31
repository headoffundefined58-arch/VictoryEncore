#include "PCH.h"

#include "DancePlayback.h"
#include "LDAAnimationClock.h"

#include <algorithm>
#include <cstdint>

namespace
{
	constexpr const char* kDanceStudioPlugin = "DanceStudioData.esl";
	constexpr RE::FormID  kLdaSelectedSong = 0x800;     // GLOB DanceStudioSelectedSong
	constexpr RE::FormID  kLdaParticipants = 0x802;     // FACT DanceStudioParticipants
	constexpr const char* kDanceTokenGlobal = "DanceStudioSelectedSong";
	constexpr const char* kParticipantsFaction = "DanceStudioParticipants";
	constexpr const char* kDanceResetEvent = "IdleForceDefaultState";
	constexpr float       kRetryInterval = 1.0f;        // upstream: retryIdle after 1s without clips
	constexpr int         kMaxRetries = 3;
}

namespace VE
{
	DancePlayback& DancePlayback::Get()
	{
		static DancePlayback instance;
		return instance;
	}

	void DancePlayback::ResolveForms()
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		songGlobal = dh
			? dh->LookupForm<RE::TESGlobal>(kLdaSelectedSong, kDanceStudioPlugin)
			: nullptr;
		faction = dh
			? dh->LookupForm<RE::TESFaction>(kLdaParticipants, kDanceStudioPlugin)
			: nullptr;
		if (!songGlobal) {
			songGlobal = RE::TESForm::LookupByEditorID<RE::TESGlobal>(kDanceTokenGlobal);
		}
		if (!faction) {
			faction = RE::TESForm::LookupByEditorID<RE::TESFaction>(kParticipantsFaction);
		}
		spdlog::info("[VictoryEncore] dance session bridge: tokenGlobal={} participantsFaction={}",
			songGlobal != nullptr, faction != nullptr);
	}

	void DancePlayback::SetToken(int a_token)
	{
		if (songGlobal) {
			songGlobal->value = static_cast<float>(a_token);
			spdlog::info("[VictoryEncore] dance token set: {} -> value={:.1f}",
				kDanceTokenGlobal, songGlobal->value);
		}
	}

	void DancePlayback::KickIdle(RE::Actor* a_actor)
	{
		if (!a_actor || a_actor->IsDead()) return;
		// OAR caches condition results per actor; clearing is required before
		// IdleForceDefaultState so the DS_* submod is (re)evaluated.
		if (auto* oar = LDAAnimationClock::Get().OARApi()) {
			oar->ClearConditionStateData(a_actor);
		}
		a_actor->NotifyAnimationGraph(RE::BSFixedString(kDanceResetEvent));
	}

	void DancePlayback::Start(const std::vector<RE::NiPointer<RE::Actor>>& a_performers, int a_token)
	{
		Stop();
		if (!Available()) {
			spdlog::warn("[VictoryEncore] cannot start dance: DanceStudioData.esl forms missing");
			return;
		}
		if (a_token <= 0) {
			spdlog::warn("[VictoryEncore] cannot start dance: invalid song token {}", a_token);
			return;
		}
		token = a_token;
		active = true;
		sawClips = false;
		elapsed = 0.0f;
		retryTimer = 0.0f;
		retriesLeft = kMaxRetries;
		for (const auto& handle : a_performers) {
			if (handle.get()) {
				performers.push_back(handle);
			}
		}
		SetToken(token);
		for (auto& handle : performers) {
			auto* actor = handle.get();
			if (!actor || actor->IsDead()) continue;
			// DS_* conditions are IsInFaction(DanceStudioParticipants) &&
			// DanceStudioSelectedSong == token; both must hold before the idle
			// replacement fires.
			if (faction && !actor->IsInFaction(faction)) {
				actor->AddToFaction(faction, 1);
				spdlog::info("[VictoryEncore] added '{}' to {} faction: now member={}",
					actor->GetName(), kParticipantsFaction, actor->IsInFaction(faction));
			}
			KickIdle(actor);
		}
		spdlog::info("[VictoryEncore] OAR DANCE START: token={} performers={} retries armed", token, performers.size());
	}

	void DancePlayback::Update(float a_delta)
	{
		if (!active) return;
		elapsed += a_delta;
		retryTimer += a_delta;
		if (elapsed < 1.0f || retryTimer < kRetryInterval) return;
		retryTimer = 0.0f;
		if (!sawClips) {
			// Upstream: if no dance clips were generated ~1s after the kick,
			// re-send ClearConditionStateData + IdleForceDefaultState so the
			// replacement takes hold on a busy/interrupted graph.
			if (LDAAnimationClock::Get().ClockedCount() > 0) {
				sawClips = true;
				spdlog::info("[VictoryEncore] OAR dance clips generated for token {}", token);
				return;
			}
			if (retriesLeft <= 0) {
				spdlog::warn("[VictoryEncore] OAR dance never generated (token={}); "
				             "check Open Animation Replacer and DanceStudioData.esl", token);
				return;
			}
			--retriesLeft;
			spdlog::info("[VictoryEncore] OAR dance kick retry {}/{} (token={})",
				kMaxRetries - retriesLeft, kMaxRetries, token);
			for (auto& handle : performers) {
				KickIdle(handle.get());
			}
		}
	}

	void DancePlayback::Stop()
	{
		if (!active && performers.empty()) return;
		SetToken(0);
		int resetCount = 0;
		for (auto& handle : performers) {
			auto* actor = handle.get();
			if (!actor || actor->IsDead()) continue;
			KickIdle(actor);
			++resetCount;
		}
		// CLib v3.6.0 has no RemoveFromFaction; leaving dancers in the data-only
		// faction is safe because every DS_* condition also requires
		// DanceStudioSelectedSong == token, which is now 0.
		spdlog::info("[VictoryEncore] OAR DANCE STOP: token={} actorsReset={}", token, resetCount);
		active = false;
		sawClips = false;
		token = 0;
		elapsed = 0.0f;
		retryTimer = 0.0f;
		retriesLeft = 0;
		performers.clear();
	}
}
