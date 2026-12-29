#pragma once

#include <string>

namespace VE
{
	struct Settings;

	struct MusicCue
	{
		float       introEnd{ 20.0f };   // seconds where intro ends / dance begins
		float       duration{ 32.0f };   // full track length (s)
		float       bpm{ 120.0f };       // detected beat rate (if available)
		float       confidence{ 0.0f };  // 0..1 strength of the detected drop
		bool        detected{ false };   // true when a confident transition was found
		bool        beatAligned{ false };
		std::string file{};
		std::string edid{};
	};

	class MusicAnalyzer
	{
	public:
		static MusicAnalyzer& Get();

		// Reads PCM WAV and locates the intro-to-groove transition by combining
		// sustained loudness steps, percussive onset density, high-frequency
		// brightness, and a beat/bar grid derived from onset autocorrelation.
		void Analyze(const std::string& a_path, const Settings& a_cfg, const std::string& a_edid = {});

		[[nodiscard]] const MusicCue& Cue() const noexcept { return cue; }

	private:
		MusicCue cue{};
	};
}
