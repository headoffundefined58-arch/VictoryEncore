#pragma once

namespace VE
{
	// C-position 360-degree orbit camera for the 1-10 dancer formation.
	// The camera revolves continuously around the fixed C-position point of
	// the final formation; it never follows or orbits an individual dancer.
	class LDACameraController
	{
	public:
		static LDACameraController& Get();

		// Starts the full 360-degree orbit around a fixed C-position point.
		// Active only when 1 <= a_count <= 10 (formation preset range).
		void  StartOrbit(const RE::NiPoint3& a_center, int a_count);
		void  Update(float a_delta);
		void  Stop();

		[[nodiscard]] bool IsActive() const noexcept { return active; }
		[[nodiscard]] int OrbitCount() const noexcept { return orbitCount; }

		// --- Camera ownership (FreeCameraState vtable slots 4/5) ---
		bool BeginOwnership();
		void EndOwnership();

		// Publishes the pose consumed by the FreeCameraState Get* hooks.
		void ApplyPose(const RE::NiPoint3& a_worldPos,
			const RE::NiPoint3& a_forward, float a_fov);

		// --- Manual camera override ---
		// LMB enters manual control (freezes the orbit and captures its pose),
		// RMB resumes the automatic 360-degree orbit.
		// Manual mapping: W = up, S = down, A = left, D = right.
		// Q / E are reserved for other direction controls.
		void UpdateManual(float a_delta);
		[[nodiscard]] bool IsManual() const noexcept { return manualActive; }
		[[nodiscard]] const RE::NiPoint3& ManualPos() const noexcept { return manualPos; }
		[[nodiscard]] const RE::NiPoint3& ManualFwd() const noexcept { return manualFwd; }
		[[nodiscard]] const RE::NiPoint3& ResumeOffset() const noexcept { return resumeOffset; }

	private:
		LDACameraController() = default;
		LDACameraController(const LDACameraController&) = delete;
		LDACameraController& operator=(const LDACameraController&) = delete;

		RE::NiPoint3  orbitCenter{};   // fixed C-position point (never moves with dancers)
		float         orbitAngle{ 0.0f };
		float         orbitRadius{ 330.0f };
		float         orbitHeight{ 135.0f };
		int           orbitCount{ 0 };
		RE::NiPoint3  lastPosePos{};   // last pose published through ApplyPose
		RE::NiPoint3  manualPos{};     // absolute manual camera position
		RE::NiPoint3  manualFwd{};     // camera direction captured on engage
		RE::NiPoint3  resumeOffset{};  // glide residue back to the auto orbit
		bool          active{ false };
		bool          manualActive{ false };
		bool          lmbWasDown{ false };
		bool          rmbWasDown{ false };
		bool          returning{ false };

		void Restore();
	};
}
