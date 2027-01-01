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

		// Victory showcase (1-10 formation): full 360-degree orbit around
		// the fixed C-position point. Never follows an individual dancer.
		void  StartOrbit(const RE::NiPoint3& a_center, int a_count);
		// Dance preview (and intro replay): orbit locked onto a live actor.
		// The orbit center is re-read from the actor every frame and the
		// camera always faces it, so the dancer can never leave the frame.
		void  StartActorOrbit(RE::Actor* a_actor, float a_radius, float a_height,
			bool a_resetAngle = true);
		// Intro hold: freeze the automatic orbit at its current angle while
		// keeping the camera pose stable; resuming continues from that angle
		// with no jump.
		void  PauseOrbit(bool a_paused);
		void  ResumeOrbit() { PauseOrbit(false); }
		[[nodiscard]] bool IsOrbitPaused() const noexcept { return orbitPaused; }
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

		RE::NiPoint3  orbitCenter{};   // fixed C point or followed actor's live position
		RE::ActorHandle orbitActor{}; // live target for preview / intro replay orbit
		bool          orbitFollowsActor{ false };
		float         orbitAngle{ 0.0f };
		float         orbitRadius{ 330.0f };
		float         orbitHeight{ 135.0f };
		int           orbitCount{ 0 };
		bool          orbitPaused{ false };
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
