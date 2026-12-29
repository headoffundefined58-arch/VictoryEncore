#pragma once

namespace VE
{
	namespace I18n
	{
		enum class Str : int
		{
			Title,
			Language,
			LangDefault,
			LangChinese,
			LangEnglish,
			General,
			Enabled,
			Followers,
			KillerShowcase,
			Music,
			Track,
			TrackHint,
			PrevTrack,
			NextTrack,
			AutoIntro,
			IntroFallback,
			IntroMin,
			IntroMax,
			AutoBPM,
			Volume,
			Rescan,
			Showcase,
			SegmentDuration,
			Transitions,
			BeatShake,
			DollyZoom,
			OrbitSpeed,
			EncoreKey,
			Dance,
			UseCatalog,
			RandomDance,
			DanceChoice,
			Save,
			Saved,
			DetectInfo,
			Count
		};

		void SetSystemChinese(bool a_chinese);
		[[nodiscard]] bool IsChinese();
		[[nodiscard]] const char* T(Str a_key);
	}
}
