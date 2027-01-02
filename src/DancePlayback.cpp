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
#include <string>
#include <unordered_set>

namespace
{
	constexpr const char* kDanceResetEvent = "IdleForceDefaultState";
	constexpr float       kRetryInterval = 0.8f;        // per-actor retry cadence
	constexpr float       kRetryWindow = 6.0f;          // only retry early in the dance
	constexpr int         kMaxPerActorRetries = 5;      // bounded graph resets
	// A kick resets the animation graph (IdleForceDefaultState), which
	// restarts the choreography. Only kick when nothing has started yet
	// (no clocked clip at all): a kick fired over an already-running dance
	// visibly snaps the dance back to its start and makes it look wooden.
	constexpr float       kNoClipGrace = 1.8f;          // wait before first rescue kick
	constexpr int         kMaxRescueRetries = 3;

	std::mutex g_triggerLock{};
	std::unordered_set<std::uint32_t> g_triggerPerformers{};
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
		if (a_actor->IsInCombat()) a_actor->StopCombat();
		auto* oar = LDAAnimationClock::Get().OARApi();
		if (oar) oar->ClearConditionStateData(a_actor);
		const bool sent = a_actor->NotifyAnimationGraph(RE::BSFixedString(kDanceResetEvent));
		spdlog::info("[VictoryEncore] dance kick: '{}' (OAR condition cleared={}, "
		             "eventSent={}, token={})", a_actor->GetName(), oar != nullptr, sent, token);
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
		allClockedLogged = false;
		retryWindowLogged = false;
		elapsed = 0.0f;
		retryTimer = 0.0f;
		perActorRetries.clear();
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
		spdlog::info("[VictoryEncore] OAR DANCE START: token={} performers={} retries armed",
			token, performers.size());
	}

	void DancePlayback::Update(float a_delta,
		const std::vector<DanceClockTarget>& a_targets, bool a_reassert)
	{
		if (!active) return;
		elapsed += a_delta;
		retryTimer += a_delta;
		if (retryTimer < kRetryInterval) return;
		retryTimer = 0.0f;

		auto& clock = LDAAnimationClock::Get();
		const std::uint32_t totalClips = clock.ClockedCount();
		if (!sawClips && totalClips > 0) {
			sawClips = true;
			spdlog::info("[VictoryEncore] OAR dance clips generated for token {}", token);
		}
		if (a_reassert) DanceTrigger::Publish(token, performers);

		// Per-dancer check: every performer must own at least one clocked
		// dance clip. A single global "sawClips" gate stopped retrying as
		// soon as ONE dancer clocked a clip, leaving the partners standing
		// in the vanilla idle for the whole song.
		const auto clockedChars = clock.ClockedCharacters();
		std::vector<RE::Actor*> pending;
		int liveTargets = 0;
		for (const auto& target : a_targets) {
			auto* actor = target.actor.get();
			if (!actor || actor->IsDead()) continue;
			++liveTargets;
			if (target.character && clockedChars.contains(target.character)) {
				continue;
			}
			pending.push_back(actor);
		}
		// Fallback when the character instances could not be resolved at
		// stage start: accept the global clock count only if it covers every
		// dancer (one clip per dancer is the minimum).
		if (liveTargets > 0 && pending.size() == static_cast<std::size_t>(liveTargets) &&
			totalClips >= static_cast<std::uint32_t>(liveTargets) &&
			clockedChars.empty()) {
			pending.clear();
		}
		if (liveTargets > 0 && pending.empty()) {
			if (!allClockedLogged) {
				allClockedLogged = true;
				spdlog::info("[VictoryEncore] OAR dance active on all {} performers "
				             "(clips={} clockedChars={})",
					liveTargets, totalClips, clockedChars.size());
			}
			return;
		}
		if (elapsed > kRetryWindow) {
			if (!retryWindowLogged && !pending.empty()) {
				retryWindowLogged = true;
				std::string names;
				for (auto* actor : pending) {
					if (!names.empty()) names += ", ";
					names += actor->GetName();
				}
				spdlog::warn("[VictoryEncore] OAR dance not clocked on: {} "
				             "(token={}, clips={}, clockedChars={})",
					names, token, totalClips, clockedChars.size());
			}
			return;
		}
		// Rescue kicks only while the dance has not started at all. Once
		// any dancer's clip is clocked, the remaining delay is a transient
		// attribution lag (the clip usually shows up within a frame); resetting
		// the graph here would restart a dance that is already playing.
		if (totalClips > 0) {
			if (!sawClips) {
				sawClips = true;
			}
			return;
		}
		if (elapsed < kNoClipGrace) return;
		for (auto* actor : pending) {
			int& tries = perActorRetries[actor->GetFormID()];
			if (tries >= kMaxRescueRetries) continue;
			++tries;
			spdlog::info("[VictoryEncore] OAR dance rescue kick for '{}' {}/{} (token={}, no clip after {:.1f}s)",
				actor->GetName(), tries, kMaxRescueRetries, token, elapsed);
			KickIdle(actor);
		}
	}

	void DancePlayback::AddPerformer(RE::Actor* a_actor, const void* a_character)
	{
		if (!active || !a_actor || a_actor->IsDead()) return;
		for (const auto& handle : performers) {
			if (handle.get() == a_actor) return;
		}
		performers.emplace_back(RE::NiPointer<RE::Actor>{ a_actor });
		perActorRetries.erase(a_actor->GetFormID());
		retryWindowLogged = false;
		allClockedLogged = false;
		DanceTrigger::Publish(token, performers);
		KickIdle(a_actor);
		spdlog::info("[VictoryEncore] OAR dance performer added mid-show: '{}' "
		             "(performers={}, char={})",
			a_actor->GetName(), performers.size(), a_character != nullptr);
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
		allClockedLogged = false;
		retryWindowLogged = false;
		token = 0;
		elapsed = 0.0f;
		retryTimer = 0.0f;
		perActorRetries.clear();
		performers.clear();
	}

	namespace DanceTrigger
	{
		void Publish(int a_token, const std::vector<RE::NiPointer<RE::Actor>>& a_performers)
		{
			std::scoped_lock lock(g_triggerLock);
			g_triggerPerformers.clear();
			for (const auto& handle : a_performers) {
				if (auto* actor = handle.get()) {
					g_triggerPerformers.insert(actor->GetFormID());
				}
			}
			g_triggerToken = a_token > 0 ? static_cast<std::uint32_t>(a_token) : 0u;
		}

		bool Matches(const RE::TESObjectREFR* a_refr, float a_token)
		{
			if (a_refr == nullptr || a_token <= 0.0f) return false;
			const auto want = static_cast<std::uint32_t>(a_token);
			std::scoped_lock lock(g_triggerLock);
			// Compare by FormID, not pointer identity: OAR may hand over a
			// different reference wrapper for an NPC than the Actor* we
			// stored, which silently kept partners out of the dance.
			return g_triggerToken == want &&
				g_triggerPerformers.count(a_refr->GetFormID()) > 0;
		}
	}
}
