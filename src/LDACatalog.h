#pragma once

#include <array>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace VE
{
	struct CameraSample
	{
		float                  time{ 0.0f };
		std::array<float, 3>   position{};
		std::array<float, 4>   rotation{}; // Unity convention: x, y, z, w
	};

	struct CameraTrack
	{
		float                       duration{ 0.0f };
		float                       fov{ 60.0f };
		float                       heightOffset{ 0.0f };
		float                       yawDegrees{ 0.0f };
		std::string                 bone{};
		std::string                 forward{ "+Y" };
		std::vector<CameraSample>   samples{};

		[[nodiscard]] bool Valid() const noexcept { return !samples.empty(); }
		[[nodiscard]] bool Sample(float a_time, std::array<float, 3>& a_position,
			std::array<float, 4>& a_rotation) const noexcept;
	};

	struct FacialMorph
	{
		std::string id{};
		float       strength{ 0.0f }; // 0..100
	};

	struct FacialSegment
	{
		std::string             channel{}; // emotion / eyes / mouth
		float                   start{ 0.0f };
		float                   end{ 0.0f };
		float                   gain{ 1.0f };
		float                   fadeIn{ 0.0f };
		float                   fadeOut{ 0.0f };
		std::vector<FacialMorph> morphs{};
	};

	struct FacialTrack
	{
		std::vector<FacialSegment> segments{};

		[[nodiscard]] bool Valid() const noexcept { return !segments.empty(); }
		void Evaluate(float a_time, float a_expression[32], float a_modifier[32],
			float a_phoneme[32]) const noexcept;
	};

	struct LDASong
	{
		int         token{ 0 };
		std::string title{};
		float       duration{ 0.0f };
		std::string packageKind{};
		std::string folder{};      // relative to LDA package root
		std::string musicFile{};   // relative to folder
		std::string cameraFile{};  // relative to folder (empty if none)
		std::string facialFile{};  // relative to folder (empty if none)
		std::string danceFemale{};
		std::string danceMale{};
		std::string oarSubmod{};   // OAR replacement submod name (DS_<token>)
		bool        classic{ false }; // classic Lets Dance Again (FNIS / ldaNNN)

		[[nodiscard]] bool HasCamera() const noexcept { return !cameraFile.empty(); }
		[[nodiscard]] bool HasFacial() const noexcept { return !facialFile.empty(); }
	};

	class LDACatalog
	{
	public:
		static LDACatalog& Get();

		// Scans "<root>/DS_*" directories and their song.json manifests.
		// Audio/dance/camera/facial stay bound to the same song package.
		void Load(const std::string& a_root);
		[[nodiscard]] const std::vector<LDASong>& Entries() const noexcept { return songs; }
		[[nodiscard]] const LDASong* ByToken(int a_token) const noexcept;
		[[nodiscard]] const LDASong* PickRandom(int a_lastToken) const noexcept;

		[[nodiscard]] std::string MusicPath(const LDASong& a_song) const;
		[[nodiscard]] CameraTrack LoadCamera(const LDASong& a_song) const;
		[[nodiscard]] FacialTrack LoadFacial(const LDASong& a_song) const;

		// Per-song intro end (seconds), detected from music.wav audio features.
		// Returns the cached analysis when available, otherwise analyzes
		// synchronously; a_fallback is used when no intro can be detected.
		[[nodiscard]] float IntroSeconds(const LDASong& a_song, float a_fallback);

		// Analyzes every song's intro on a background thread so the first
		// showcase start does not hitch on a fresh install.
		void WarmIntroCache();

	private:
		std::string       root{};
		std::vector<LDASong> songs{};
		mutable std::mutex introMutex{};
		std::unordered_map<int, float> introCache{};

		LDACatalog() = default;
		LDACatalog(const LDACatalog&) = delete;
		LDACatalog& operator=(const LDACatalog&) = delete;
	};
}
