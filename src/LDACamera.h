#pragma once

namespace VE
{
	// LDA:R camera ownership model (FreeCameraState vtable slots 4/5).
	// The engine reads the pose from us every frame; nothing recomputes it,
	// so there is no tug-of-war with the third-person state or camera mods.
	//
	// Manual camera control (mouse look / WASD movement) has been removed.
	// While a dance runs, the performer is treated as idle and the
	// independent IdleCinematicCamera module supplies the shot.
	class LDACameraController
	{
	public:
		static LDACameraController& Get();

		void  StartCinematic(RE::Actor* a_dancer);
		void  Update(float a_delta);
		void  Stop();

		[[nodiscard]] bool IsActive() const noexcept { return active; }

		// --- Camera ownership (FreeCameraState vtable slots 4/5) ---
		bool BeginOwnership();
		void EndOwnership();

		// Publishes the pose consumed by the FreeCameraState Get* hooks.
		void ApplyPose(const RE::NiPoint3& a_worldPos,
			const RE::NiPoint3& a_forward, float a_fov);

		[[nodiscard]] RE::Actor* Dancer() const noexcept { return dancer.get(); }

	private:
		LDACameraController() = default;
		LDACameraController(const LDACameraController&) = delete;
		LDACameraController& operator=(const LDACameraController&) = delete;

		RE::NiPointer<RE::Actor> dancer{};
		bool active{ false };

		void Restore();
	};

	// Independent idle cinematic camera module.
	// Dancing counts as the idle state: once the dance starts this module
	// replaces camera control with a continuous 360-degree cinematic orbit.
	// It is enabled by `bidlecinematiccamera` (default on) and speed is set
	// by `cameraorbitspeed`; when disabled, the vanilla / Cinemacam idle
	// camera is left completely untouched. No manual input is bound.
	class IdleCinematicCamera
	{
	public:
		static IdleCinematicCamera& Get();

		void Begin(RE::Actor* a_dancer);
		void Update(float a_delta);
		void Reset();

		[[nodiscard]] bool IsOrbiting() const noexcept { return orbiting; }

	private:
		IdleCinematicCamera() = default;
		IdleCinematicCamera(const IdleCinematicCamera&) = delete;
		IdleCinematicCamera& operator=(const IdleCinematicCamera&) = delete;

		float orbitAngle{ 0.0f };
		bool  orbiting{ false };
	};
}
