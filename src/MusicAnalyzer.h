#pragma once

#include <string>

namespace VE
{
	struct Settings;

	struct MusicCue
	{
		float                 introEnd{ 20.0f };  // seconds where the intro ends / dance begins
		float                 duration{ 32.0f };  // full track length (s)
		float                 bpm{ 120.0f };      // detected beat rate (if available)
		bool                  detected{ false };  // true when the WAV was parsed
		std::string           file{};
	};

	class MusicAnalyzer
	{
	public:
		static MusicAnalyzer& Get();

		// Reads PCM WAV and locates the intro-to-drop transition by combining
		// sustained loudness steps with percussive onset-density steps.
		void Analyze(const std::string& a_path, const Settings& a_cfg);

		[[nodiscard]] const MusicCue& Cue() const noexcept { return cue; }

	private:
		MusicCue cue{};
	};
}
