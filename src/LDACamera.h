#pragma once

#include "LDACatalog.h"

#include <array>

namespace VE
{
	// LDA:R camera ownership model (replicated from Lets-Dance-Again-Reprise
	// runtime/plugin.cpp): while we own the camera the PlayerCamera is switched
	// to the FreeCameraState, and FreeCameraState's GetRotation/GetTranslation
	// vtable slots (4/5) are overridden to return our authored pose. The engine
	// reads the pose from us every frame — nothing else recomputes it, so
	// there is no tug-of-war with the third-person state.
	class LDACameraController
	{
	public:
		static LDACameraController& Get();

		// Authored choreography camera only. When the dance ships no camera
		// track this class does nothing: the idle cinematic orbit lives in
		// IdleCinematicCamera as an independent, opt-out module.
		void  Start(const CameraTrack* a_track, RE::Actor* a_dancer);
		void  Update(float a_musicTime, float a_delta);
		void  Stop();

		[[nodiscard]] bool IsActive() const noexcept { return active; }

		// --- Camera ownership (also used by the montage intro camera) ---
		// Installs the FreeCameraState hooks, saves the player's camera mode,
		// and switches the PlayerCamera to free camera. Idempotent.
		bool BeginOwnership();
		// Releases ownership: restores the saved camera mode, FOV and target.
		void EndOwnership();

		// Publishes the pose consumed by the FreeCameraState Get* hooks.
		// Begins ownership automatically if not owned yet.
		void ApplyPose(const RE::NiPoint3& a_worldPos,
			const RE::NiPoint3& a_forward, float a_fov);

		// --- Manual camera override (interactive scene) ---
		// W/S forward+back, A/D strafe, R/F lift. Any of these interrupts the
		// automatic camera; 3 s without input smoothly returns to the
		// automatic pose (exponential decay of the accumulated offset).
		void UpdateManual(float a_delta);
		[[nodiscard]] const RE::NiPoint3& ManualOffset() const noexcept { return manualOffset; }
		[[nodiscard]] bool IsManual() const noexcept { return manual; }

	private:
		LDACameraController() = default;
		LDACameraController(const LDACameraController&) = delete;
		LDACameraController& operator=(const LDACameraController&) = delete;

		const CameraTrack* track{ nullptr };
		RE::NiPointer<RE::Actor> dancer{};
		RE::NiPoint3  anchorPos{};
		float         anchorYaw{ 0.0f };
		RE::NiPoint3  smoothPos{};   // live-follow: exponentially smoothed dancer anchor
		float         smoothYaw{ 0.0f };
		bool          smoothInit{ false };
		RE::NiPoint3  lastForward{ 1.0f, 0.0f, 0.0f };
		RE::NiPoint3  manualOffset{};  // accumulated manual camera displacement
		float         idleTimer{ 0.0f };
		bool          active{ false };
		bool          manual{ false };
		bool          returning{ false };

		void Restore();
	};

	// Independent idle cinematic camera module. Replaces the vanilla rotating
	// idle camera ONLY when all of these hold:
	//   1. the dance animation ships no camera track,
	//   2. the feature is enabled in the ini (bidlecinematiccamera),
	//   3. the player is not touching any controls.
	// Otherwise it ends ownership and the vanilla (or Cinemacam) idle camera
	// runs untouched. Fully decoupled from the authored camera main flow.
	class IdleCinematicCamera
	{
	public:
		static IdleCinematicCamera& Get();

		// Called once per frame while a dance without a camera track runs.
		void Update(RE::Actor* a_dancer, float a_delta);
		// Releases the camera if this module currently owns it.
		void Reset();

		[[nodiscard]] bool IsOrbiting() const noexcept { return orbiting; }

	private:
		IdleCinematicCamera() = default;
		IdleCinematicCamera(const IdleCinematicCamera&) = delete;
		IdleCinematicCamera& operator=(const IdleCinematicCamera&) = delete;

		float idleTimer{ 0.0f };
		float orbitAngle{ 0.0f };
		bool  orbiting{ false };
	};
}
