#include "PCH.h"

#include "DancePlayback.h"
#include "LDAAnimationClock.h"

#include <algorithm>
#include <cstdint>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <mutex>
#include <unordered_set>

namespace
{
	constexpr const char* kDanceResetEvent = "IdleForceDefaultState";
	constexpr float       kRetryInterval = 1.0f;        // upstream: retryIdle after 1s without clips
	constexpr int         kMaxRetries = 3;

	std::mutex g_triggerLock{};
	std::unordered_set<const void*> g_triggerPerformers{};
	std::uint32_t g_triggerToken{ 0 };
}

namespace VE
{
	DancePlayback& DancePlayback::Get()
	{
		static DancePlayback instance;
		return instance;
	}

	bool DancePlayback::Available()
	{
		return ::GetModuleHandleW(L"OpenAnimationReplacer.dll") != nullptr;
	}

	void DancePlayback::SetToken(int a_token)
	{
		token = a_token;
	}

	void DancePlayback::KickIdle(RE::Actor* a_actor)
	{
		if (!a_actor || a_actor->IsDead()) return;
		// Do not gate on SMFMenu::IsMainMenuOpen(): a false positive leaves
		// OAR's cached condition stale and the actor stuck in vanilla idle.
		// The menu-close gate lives in Showcase::OnFrame before any preview
		// or dance starts, so KickIdle only runs when a show is launching
		// or ending.
		auto* oar = LDAAnimationClock::Get().OARApi();
		if (oar) oar->ClearConditionStateData(a_actor);
		a_actor->NotifyAnimationGraph(RE::BSFixedString(kDanceResetEvent));
		spdlog::info("[VictoryEncore] dance kick: '{}' (OAR condition cleared={}, "
		             "token={})", a_actor->GetName(), oar != nullptr, token);
	}

	void DancePlayback::Start(const std::vector<RE::NiPointer<RE::Actor>>& a_performers, int a_token)
	{
		Stop();
		if (!Available()) {
			spdlog::warn("[VictoryEncore] cannot start dance: Open Animation Replacer not loaded");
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
		// Publish the trigger snapshot first: the VEDanceToken OAR condition
		// reads it while evaluating the dancers' idle.
		DanceTrigger::Publish(token, performers);
		for (auto& handle : performers) {
			auto* actor = handle.get();
			if (!actor || actor->IsDead()) continue;
			KickIdle(actor);
		}
		spdlog::info("[VictoryEncore] OAR DANCE START: token={} performers={} retries armed", token, performers.size());
	}

	void DancePlayback::Update(float a_delta,
		const std::vector<DanceClockTarget>& a_targets, bool a_reassert)
	{
		if (!active) return;
		elapsed += a_delta;
		retryTimer += a_delta;
		if (elapsed < 1.0f || retryTimer < kRetryInterval) return;
		retryTimer = 0.0f;
		auto& clock = LDAAnimationClock::Get();
		if (!sawClips) {
			// Upstream: if no dance clips were generated ~1s after the kick,
			// re-send ClearConditionStateData + IdleForceDefaultState so the
			// replacement takes hold on a busy/interrupted graph.
			if (clock.ClockedCount() > 0) {
				sawClips = true;
				spdlog::info("[VictoryEncore] OAR dance clips generated for token {}", token);
				return;
			}
			if (retriesLeft <= 0) {
				spdlog::warn("[VictoryEncore] OAR dance never generated (token={}); "
				             "check Open Animation Replacer and the Dance Studio packages", token);
				return;
			}
			--retriesLeft;
			spdlog::info("[VictoryEncore] OAR dance kick retry {}/{} (token={})",
				kMaxRetries - retriesLeft, kMaxRetries, token);
			for (auto& handle : performers) {
				KickIdle(handle.get());
			}
			return;
		}
		// Priority guard: refresh the published trigger snapshot so OAR's
		// VEDanceToken condition stays armed. NEVER send IdleForceDefaultState
		// after the dance has started: a forced graph reset mid-show emits
		// equipment/ArmorAttachEvent into hdtSMP64's TBB frame sync while it
		// waits on its own task group (std::system_error "resource deadlock
		// would occur" -> uncaught C++ exception -> CTD). The initial kick and
		// bounded early retries above are the only graph resets needed.
		(void)a_targets;
		if (!a_reassert) return;
		DanceTrigger::Publish(token, performers);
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
		DanceTrigger::Publish(0, {});
		spdlog::info("[VictoryEncore] OAR DANCE STOP: token={} actorsReset={}", token, resetCount);
		active = false;
		sawClips = false;
		token = 0;
		elapsed = 0.0f;
		retryTimer = 0.0f;
		retriesLeft = 0;
		performers.clear();
	}

	namespace DanceTrigger
	{
		void Publish(int a_token, const std::vector<RE::NiPointer<RE::Actor>>& a_performers)
		{
			std::scoped_lock lock(g_triggerLock);
			g_triggerPerformers.clear();
			for (const auto& handle : a_performers) {
				if (handle.get()) {
					g_triggerPerformers.insert(static_cast<const void*>(handle.get()));
				}
			}
			g_triggerToken = a_token > 0 ? static_cast<std::uint32_t>(a_token) : 0u;
		}

		bool Matches(const RE::TESObjectREFR* a_refr, float a_token)
		{
			if (a_refr == nullptr || a_token <= 0.0f) return false;
			const auto want = static_cast<std::uint32_t>(a_token);
			std::scoped_lock lock(g_triggerLock);
			return g_triggerToken == want && g_triggerPerformers.count(static_cast<const void*>(a_refr)) > 0;
		}
	}
}
