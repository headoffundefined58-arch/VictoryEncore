#include "PCH.h"

#include "DancePlayback.h"

#include <algorithm>
#include <cstdint>

namespace
{
	constexpr const char* kDanceStudioPlugin = "DanceStudioData.esl";
	constexpr RE::FormID  kLdaSelectedSong = 0x800;
	constexpr const char* kDanceTokenGlobal = "DanceStudioSelectedSong";
	constexpr const char* kDanceResetEvent = "IdleForceDefaultState";
	constexpr float       kReapplyInterval = 0.30f;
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
		danceTokenGlobal = dh
			? dh->LookupForm<RE::TESGlobal>(kLdaSelectedSong, kDanceStudioPlugin)
			: nullptr;
		if (!danceTokenGlobal) {
			danceTokenGlobal = RE::TESForm::LookupByEditorID<RE::TESGlobal>(kDanceTokenGlobal);
		}
		spdlog::info("[VictoryEncore] dance playback bridge: oarToken={}",
			danceTokenGlobal != nullptr);
	}

	void DancePlayback::SetOarBridge(bool a_on, int a_token)
	{
		if (danceTokenGlobal) {
			danceTokenGlobal->value = static_cast<float>(a_on ? a_token : 0);
		}
	}

	void DancePlayback::Fire()
	{
		if (!activeEntry || activeEntry->event.empty()) {
			return;
		}
		const RE::BSFixedString event(activeEntry->event.c_str());
		for (auto& handle : performers) {
			if (auto* actor = handle.get(); actor && !actor->IsDead()) {
				actor->NotifyAnimationGraph(event);
			}
		}
	}

	void DancePlayback::Start(const std::vector<RE::NiPointer<RE::Actor>>& a_performers,
		const DanceEntry& a_entry, float a_duration)
	{
		Stop();
		if (a_entry.event.empty()) {
			spdlog::warn("[VictoryEncore] cannot start dance: empty event for token {}", a_entry.token);
			return;
		}
		active = true;
		outro = false;
		elapsed = 0.0f;
		duration = std::max(0.0f, a_duration);
		reapplyTimer = 0.0f;
		bootstrapLeft = 3;  // Re-send the event briefly so a busy graph picks it up.
		activeEntry = &a_entry;
		for (const auto& handle : a_performers) {
			if (handle.get()) {
				performers.push_back(handle);
			}
		}
		SetOarBridge(true, a_entry.token);
		Fire();
		spdlog::info("[VictoryEncore] DANCE PLAYBACK START: event={} '{}' clip={} "
		             "duration={:.2f}s performers={} acyclic={}",
			a_entry.event, a_entry.title, a_entry.hkx, duration, performers.size(),
			a_entry.acyclic);
	}

	void DancePlayback::Update(float a_delta)
	{
		if (!active) {
			return;
		}
		elapsed += a_delta;
		if (elapsed >= duration) {
			Stop();
			return;
		}
		if (outro || bootstrapLeft <= 0) {
			return;  // Do not re-send after bootstrap; that would restart the clip.
		}
		reapplyTimer += a_delta;
		if (reapplyTimer >= kReapplyInterval) {
			reapplyTimer = 0.0f;
			--bootstrapLeft;
			Fire();
		}
	}

	void DancePlayback::OnSection(MusicSectionType a_section)
	{
		if (!active) {
			return;
		}
		if (a_section == MusicSectionType::kChorus) {
			Fire();  // Re-sync the dance to the chorus downbeat.
		} else if (a_section == MusicSectionType::kOutro) {
			outro = true;
		}
	}

	void DancePlayback::Stop()
	{
		if (!active && performers.empty()) {
			return;
		}
		SetOarBridge(false, 0);
		const RE::BSFixedString reset(kDanceResetEvent);
		int resetCount = 0;
		for (auto& handle : performers) {
			if (auto* actor = handle.get(); actor && !actor->IsDead()) {
				actor->NotifyAnimationGraph(reset);
				++resetCount;
			}
		}
		spdlog::info("[VictoryEncore] DANCE PLAYBACK STOP: token={} actorsReset={}",
			ActiveToken(), resetCount);
		active = false;
		outro = false;
		activeEntry = nullptr;
		elapsed = 0.0f;
		duration = 0.0f;
		reapplyTimer = 0.0f;
		bootstrapLeft = 0;
		performers.clear();
	}
}
