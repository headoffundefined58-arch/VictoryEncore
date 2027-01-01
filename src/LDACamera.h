#pragma once

namespace VE
{
	// Default free-camera control for the showcase.
	//
	// The camera is taken over at its current default pose and is completely
	// free from then on:
	//   * Mouse movement turns the view (yaw / pitch). Nothing auto-aims,
	//     locks onto, or follows any dancer's facing.
	//   * WASD moves the camera position only (W = rise, S = descend,
	//     A = strafe left, D = strafe right); it never rotates the view.
	//   * No dance-preset camera track and no automatic orbit are used.
	//   * Q / E are not bound to anything.
	class LDACameraController
	{
	public:
		static LDACameraController& Get();

		// Takes over the engine camera at the current default pose and enters
		// free-camera mode (mouse look + WASD position).
		void  StartFreeCamera();
		void  Update(float a_delta);
		void  Stop();

		[[nodiscard]] bool IsActive() const noexcept { return active; }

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

		RE::NiPoint3  freePos{};      // absolute free-camera world position
		float         yaw{ 0.0f };    // radians; 0 faces +Y, increases turning right
		float         pitch{ 0.0f };  // radians; positive looks up
		float         fov{ 70.0f };
		bool          active{ false };

		void Restore();
	};
}
