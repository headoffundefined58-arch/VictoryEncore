#pragma once

#include "LDACatalog.h"

#include <array>

namespace VE
{
	// Plays the authored LDA:R camera track, with WASD manual camera offsets
	// and automatic return to the default track after an idle timeout.
	// When a song has no camera track, falls back to a smooth idle-camera
	// orbit (replacing the vanilla selfie camera) with the same manual control.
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

		// Writes a world-space camera position and look direction through the
		// third-person state after the engine's own camera update.
		static void ApplyPose(RE::Actor* a_focus, const RE::NiPoint3& a_worldPos,
			const RE::NiPoint3& a_forward, float a_fov);

	private:
		LDACameraController() = default;
		LDACameraController(const LDACameraController&) = delete;
		LDACameraController& operator=(const LDACameraController&) = delete;

		const CameraTrack* track{ nullptr };
		RE::NiPointer<RE::Actor> dancer{};
		RE::NiPoint3  anchorPos{};
		float         anchorYaw{ 0.0f };
		float         idleTimeout{ 4.0f };
		float         orbitSpeed{ 18.0f };
		float         idleTimer{ 0.0f };
		float         orbitAngle{ 0.0f };
		RE::NiPoint3  manualOffset{};
		RE::NiPoint3  lastForward{ 1.0f, 0.0f, 0.0f };
		bool          active{ false };
		bool          manual{ false };
		bool          returning{ false };
		bool          saved{ false };
		bool          savedFirstPerson{ false };
		float         savedFOV{ 0.0f };
		RE::ActorHandle savedTarget{};
		RE::NiPoint3  savedTranslation{};
		RE::NiQuaternion savedRotation{};

		void Restore();
	};
}
