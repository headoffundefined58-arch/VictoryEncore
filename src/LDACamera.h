#pragma once

#include "LDACatalog.h"

namespace VE
{
	// Showcase camera controller (owns PlayerCamera's FreeCameraState through
	// vtable slots 4/5, the same technique LDA:R uses).
	//
	// Modes:
	//   * Preset camera (default while a show runs): follows the song's
	//     authored camera track (camera.samples.json) around the lead dancer
	//     at the stage centre. Songs without a track use a built-in orbit
	//     around the dancer so the dancer is always in frame.
	//   * Free camera: any camera input (mouse look / WASD) hands the shot to
	//     the player from the current preset pose (no jump). After 5 s with
	//     no camera input the preset showcase camera takes the shot back.
	//
	// Cinemacam interop: while the showcase camera is active we borrow the
	// camera from Cinemacam (Cinemacam_RequestCamera) so it fully leaves the
	// camera to us, and release it (Cinemacam_ReleaseCamera) when the show
	// ends and the engine camera has been restored.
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

		[[nodiscard]] bool IsActive() const noexcept { return active; }
		[[nodiscard]] bool IsFree() const noexcept { return active && freeActive; }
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
		bool                     freeActive{ false };

		// free camera state
		RE::NiPoint3 freePos{};
		float        yaw{ 0.0f };
		float        pitch{ 0.0f };
		float        fov{ 60.0f };
		float        idleTimer{ 0.0f };

		bool ComputeShowcasePose(float a_time, RE::NiPoint3& a_pos,
			RE::NiQuaternion& a_lookDir, float& a_fov) const;
		void PublishFree();
		void EnterFreeFromPreset(const RE::NiQuaternion& a_lookDir, const RE::NiPoint3& a_pos, float a_fov);
	};
}
