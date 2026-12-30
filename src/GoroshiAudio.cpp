#include "PCH.h"

#include "GoroshiAudio.h"

#include <algorithm>

namespace VE
{
	GoroshiAudio& GoroshiAudio::Get()
	{
		static GoroshiAudio instance;
		return instance;
	}

	bool GoroshiAudio::Load(const std::string& a_editorID, float a_duration)
	{
		Stop();
		auto* manager = RE::BSAudioManager::GetSingleton();
		if (!manager || a_editorID.empty() || a_duration <= 0.0f) return false;
		manager->BuildSoundDataFromEditorID(handle, a_editorID.c_str(), 0x1A);
		valid = handle.IsValid();
		duration = a_duration;
		elapsedAtStop = 0.0f;
		if (!valid) {
			spdlog::warn("[VictoryEncore] audio editorID not found: {}", a_editorID);
		}
		return valid;
	}

	bool GoroshiAudio::Play(float a_volume)
	{
		if (!valid) return false;
		volume = (std::clamp)(a_volume, 0.0f, 1.0f);
		handle.SetVolume(volume);
		if (!handle.Play()) {
			spdlog::warn("[VictoryEncore] BSAudioManager failed to start playback");
			return false;
		}
		started = std::chrono::steady_clock::now();
		elapsedAtStop = 0.0f;
		playing = true;
		return true;
	}

	void GoroshiAudio::Stop()
	{
		if (playing) {
			elapsedAtStop = Position();
			handle.Stop();
		}
		playing = false;
		valid = false;
		duration = 0.0f;
	}

	void GoroshiAudio::SetVolume(float a_volume)
	{
		volume = (std::clamp)(a_volume, 0.0f, 1.0f);
		if (valid) handle.SetVolume(volume);
	}

	float GoroshiAudio::Position() const noexcept
	{
		if (!playing) return elapsedAtStop;
		const auto now = std::chrono::steady_clock::now();
		const float secs = std::chrono::duration<float>(now - started).count();
		return (std::clamp)(secs, 0.0f, duration);
	}
}
