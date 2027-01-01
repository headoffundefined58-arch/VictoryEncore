#pragma once

namespace VE
{
	// Showcase free camera with automatic hand-back to the vanilla idle /
	// Cinemacam cinematic camera.
	//
	// The performance starts in free-camera mode: mouse moves the view,
	// WASD moves the camera position (W/S up/down, A/D strafe). After 5
	// seconds without camera input, ownership is released and the dancer is
	// marked as vanilla idle so Cinemacam's "Start When Idle" cinematic mode
	// (or the vanilla idle camera) takes over the shot. Any new camera input
	// re-enters free camera from the current pose without a jump.
	class LDACameraController
	{
	public:
		static LDACameraController& Get();

		void  StartFreeCamera();
		// Returns true while free camera still owns the shot; false once the
		// 5 s idle hand-back has happened.
		bool  Update(float a_delta);
		void  Stop();

		[[nodiscard]] bool IsActive() const noexcept { return active; }
		[[nodiscard]] bool IsFree() const noexcept { return active && freeActive; }

		// --- Camera ownership (FreeCameraState vtable slots 4/5) ---
		bool BeginOwnership();
		void EndOwnership();

		// Publishes the pose consumed by the FreeCameraState Get* hooks.
		void ApplyPose(const RE::NiPoint3& a_worldPos,
			const RE::NiPoint3& a_forward, float a_fov);

	private:
		LDACameraController() = default;
		LDACameraController(const LDACameraController&) = delete;
		LDACameraController& operator=(const LDACameraController&) = delete;

		RE::NiPoint3  freePos{};
		float         yaw{ 0.0f };
		float         pitch{ 0.0f };
		float         fov{ 70.0f };
		float         idleTimer{ 0.0f };
		bool          freeActive{ false };
		bool          active{ false };

		void Restore();
		void CaptureCurrentPose();
	};
}
