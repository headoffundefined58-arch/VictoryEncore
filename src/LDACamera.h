#pragma once

#include "LDACatalog.h"

namespace VE
{
	// Showcase camera controller (owns PlayerCamera's FreeCameraState through
	// vtable slots 4/5, the same technique LDA:R uses).
	//
	// There is no manual camera mode: for the entire performance the camera
	// follows the song's authored camera track around the lead dancer, or a
	// built-in orbit centred on the dancer when no track is available. Any
	// sample whose position is not anchored to the stage is rejected so the
	// shot can never cut away to a location without the dancer.
	//
	// While the show runs we borrow the camera from Cinemacam
	// (Cinemacam_RequestCamera) and suppress the vanilla auto-vanity camera,
	// so neither can replace the dancer framing. Both are restored on Stop().
	class LDACameraController
	{
	public:
		static LDACameraController& Get();

		// Starts the showcase camera around a_subject. a_track may be null or
		// invalid (orbit fallback).
		void Start(RE::Actor* a_subject, const CameraTrack* a_track);
		// Per-frame update. a_musicTime is the showcase master clock (seconds).
		void Update(float a_delta, float a_musicTime);
		void Stop();

		// Actors the camera must never enter: the shot is pushed out of a
		// body capsule around each of them (occlusion / anti-penetration).
		void SetBodyActors(std::vector<RE::NiPointer<RE::Actor>> a_actors);

		[[nodiscard]] bool IsActive() const noexcept { return active; }
		[[nodiscard]] bool HasPresetTrack() const noexcept { return presetTrack.Valid(); }

		// --- Camera ownership (FreeCameraState vtable slots 4/5) ---
		bool BeginOwnership();
		void EndOwnership();

		// Publishes a pose consumed by the GetRotation/GetTranslation hooks.
		// a_lookDir is the desired camera orientation in Look convention
		// (local +Y forward, +Z up) in world space.
		void ApplyPose(const RE::NiPoint3& a_worldPos, const RE::NiQuaternion& a_lookDir, float a_fov);

	private:
		LDACameraController() = default;
		LDACameraController(const LDACameraController&) = delete;
		LDACameraController& operator=(const LDACameraController&) = delete;

		RE::NiPointer<RE::Actor> subject{};
		CameraTrack              presetTrack{};
		bool                     active{ false };
		// Performer capsules kept out of the shot + smoothing state for the
		// applied camera position (pull-back moves must feel natural).
		std::vector<RE::NiPointer<RE::Actor>> bodies{};
		RE::NiPoint3             smoothPos{};
		bool                     smoothInit{ false };

		bool ComputeShowcasePose(float a_time, RE::NiPoint3& a_pos,
			RE::NiQuaternion& a_lookDir, float& a_fov) const;
		void ResolveBodyCollision(RE::NiPoint3& a_pos) const;
	};
}
