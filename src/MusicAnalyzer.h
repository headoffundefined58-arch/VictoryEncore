#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace VE
{
	enum class MusicSectionType
	{
		kIntro,
		kVerse,
		kChorus,
		kInterlude,
		kOutro,
	};

	const char* MusicSectionName(MusicSectionType a_type) noexcept;

	struct MusicSegment
	{
		MusicSectionType type{ MusicSectionType::kIntro };
		float             start{ 0.0f };
		float             end{ 0.0f };
		float             energy{ 0.0f };      // normalized 0..1
		float             vocal{ 0.0f };       // normalized 0..1
		float             density{ 0.0f };     // normalized onset density 0..1
		float             brightness{ 0.0f };  // normalized 0..1
		float             score{ 0.0f };       // combined fullness 0..1
		float             confidence{ 0.0f };  // boundary strength 0..1
	};

	struct MusicCue
	{
		float                   introEnd{ 0.0f };       // intro -> first vocal/groove section
		float                   verseStart{ 0.0f };     // first verse (0 if absent)
		float                   chorusStart{ 0.0f };    // first chorus (0 if absent)
		float                   interludeStart{ 0.0f };// first interlude (0 if absent)
		float                   outroStart{ 0.0f };     // outro start (0 if absent)
		float                   duration{ 0.0f };       // full track length (s)
		float                   bpm{ 120.0f };          // detected beat rate
		float                   confidence{ 0.0f };     // 0..1 strength of the detected structure
		bool                    detected{ false };      // true when a real PCM WAV was analyzed
		bool                    beatAligned{ false };
		std::string             file{};
		std::string             edid{};
		std::vector<MusicSegment> sections{};

		[[nodiscard]] MusicSectionType SectionAt(float a_time) const noexcept;
		[[nodiscard]] bool Has(MusicSectionType a_type) const noexcept;
	};

	class MusicAnalyzer
	{
	public:
		static MusicAnalyzer& Get();

		// Decodes a PCM WAV and derives its full song structure (intro / verse /
		// chorus / interlude / outro) from audio features only. No hardcoded
		// seconds, no filename conventions, no modification of the WAV.
		void Analyze(const std::string& a_path, const std::string& a_edid = {});

		// Same analysis on already-decoded mid/side channels; public for offline
		// unit tests of the exact DLL code path.
		static MusicCue AnalyzeChannels(const std::vector<float>& a_mid,
			const std::vector<float>& a_side, float a_sampleRate,
			const std::string& a_name = {}, const std::string& a_edid = {});

		void SetCue(const MusicCue& a_cue) { cue = a_cue; }
		[[nodiscard]] const MusicCue& Cue() const noexcept { return cue; }

	private:
		MusicCue cue{};
	};
}
