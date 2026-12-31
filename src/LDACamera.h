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

		void  Start(const CameraTrack* a_track, RE::Actor* a_dancer,
			float a_idleTimeout, float a_orbitSpeed);
		void  Update(float a_musicTime, float a_delta);
		void  Stop();

		[[nodiscard]] bool IsActive() const noexcept { return active; }
		[[nodiscard]] bool IsManual() const noexcept { return manual; }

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
		float         idleTimeout{ 4.0f };
		float         orbitSpeed{ 18.0f };
		float         idleTimer{ 0.0f };
		float         orbitAngle{ 0.0f };
		RE::NiPoint3  manualOffset{};
		RE::NiPoint3  lastForward{ 1.0f, 0.0f, 0.0f };
		bool          active{ false };
		bool          manual{ false };
		bool          returning{ false };

		void Restore();
	};
}
