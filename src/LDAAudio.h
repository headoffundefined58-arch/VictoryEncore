#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>

namespace VE
{
	// PCM16 WAV playback bound to one LDA:R song package. Uses WinMM waveOut
	// so the exact music.wav shipped with the dance/camera/facial track plays.
	class LDAAudio
	{
	public:
		static LDAAudio& Get();

		bool  Load(const std::string& a_path);
		bool  Play(float a_volume);
		void  Stop();
		void  Update();
		void  SetVolume(float a_volume);
		[[nodiscard]] float Volume() const noexcept { return volume; }
		[[nodiscard]] float Position() const noexcept;
		[[nodiscard]] float Duration() const noexcept { return duration; }
		[[nodiscard]] bool  IsPlaying() const noexcept { return active; }
		[[nodiscard]] const std::string& File() const noexcept { return file; }

	private:
		LDAAudio() = default;
		LDAAudio(const LDAAudio&) = delete;
		LDAAudio& operator=(const LDAAudio&) = delete;

		struct Buffer
		{
			WAVEHDR        header{};
			std::vector<char> data{};
			bool           submitted{ false };
		};

		std::string              file{};
		std::vector<char>        pcm{};
		int                      channels{ 2 };
		int                      sampleRate{ 44100 };
		int                      blockAlign{ 4 };
		float                    duration{ 0.0f };
		float                    volume{ 0.85f };
		bool                     active{ false };
		std::size_t              readOffset{ 0 };
		HWAVEOUT                 device{ nullptr };
		std::vector<Buffer>      buffers{};
		std::chrono::steady_clock::time_point startedAt{};
		float                    startOffset{ 0.0f };

		bool  Refill(Buffer& a_buffer);
		void  ReleaseDevice();
	};
}
