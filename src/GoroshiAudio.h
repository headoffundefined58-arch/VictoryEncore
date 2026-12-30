#pragma once

#include <chrono>
#include <string>

namespace VE
{
	// Plays Goroshi's SNDR tracks through Skyrim's native BSAudioManager so the
	// shipped .xwm (XMA2) music decodes identically to the working mod. A
	// steady_clock timer supplies the common playback clock.
	class GoroshiAudio
	{
	public:
		static GoroshiAudio& Get();
		bool Load(const std::string& a_editorID, float a_duration);
		bool Play(float a_volume);
		void Stop();
		void SetVolume(float a_volume);
		[[nodiscard]] float Position() const noexcept;
		[[nodiscard]] float Duration() const noexcept { return duration; }
		[[nodiscard]] bool IsPlaying() const noexcept { return playing; }

	private:
		RE::BSSoundHandle handle{};
		std::chrono::steady_clock::time_point started{};
		float elapsedAtStop{ 0.0f };
		float volume{ 0.85f };
		float duration{ 0.0f };
		bool playing{ false };
		bool valid{ false };
	};
}
