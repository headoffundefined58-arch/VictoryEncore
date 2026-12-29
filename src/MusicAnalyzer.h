#pragma once

#include <string>

namespace VE
{
	struct MusicCue
	{
		float       introEnd{ 0.0f };   // seconds where intro ends / dance begins (audio-derived)
		float       duration{ 0.0f };   // full track length (s)
		float       bpm{ 120.0f };      // detected beat rate
		float       confidence{ 0.0f }; // 0..1 strength of the detected transition
		bool        detected{ false };  // true when a real PCM WAV was analyzed
		bool        beatAligned{ false };
		std::string file{};
		std::string edid{};
	};

	class MusicAnalyzer
	{
	public:
		static MusicAnalyzer& Get();

		// Pure audio-feature analysis of the whole PCM WAV: locates the strongest
		// sustained intro-to-groove transition (loudness step + onset density +
		// brightness), refined to the nearest strong onset/beat. No hardcoded
		// seconds, no fixed intro bounds, no fallback timer.
		void Analyze(const std::string& a_path, const std::string& a_edid = {});

		void SetCue(const MusicCue& a_cue) { cue = a_cue; }
		[[nodiscard]] const MusicCue& Cue() const noexcept { return cue; }

	private:
		MusicCue cue{};
	};
}
