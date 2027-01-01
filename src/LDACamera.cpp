#include "PCH.h"

#include "LDACamera.h"
#include "Platform.h"
#include "Settings.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

namespace
{
	constexpr float kPi = 3.14159265358979323846f;
	constexpr float kDegToRad = kPi / 180.0f;

	// LDA:R: FreeCameraState vtable slots 4 (GetRotation) and 5
	// (GetTranslation) are overridden while the session owns the camera.
	constexpr std::size_t kRotationSlot = 4;
	constexpr std::size_t kTranslationSlot = 5;

	using GetRotFn = void (*)(RE::TESCameraState*, RE::NiQuaternion&);
	using GetTrnFn = void (*)(RE::TESCameraState*, RE::NiPoint3&);

	std::atomic<bool> g_hooksInstalled{ false };
	std::atomic<bool> g_owned{ false };
	GetRotFn g_originalRotation{ nullptr };
	GetTrnFn g_originalTranslation{ nullptr };

	std::mutex g_poseLock{};
	RE::NiPoint3     g_posePos{};
	RE::NiQuaternion g_poseRot{};
	bool             g_poseValid{ false };

	bool g_saved{ false };
	bool g_wasFreeCam{ false };
	bool g_savedFirstPerson{ false };
	float g_savedFOV{ 0.0f };
	RE::ActorHandle g_savedTarget{};
	RE::BSTSmartPointer<RE::TESCameraState> g_savedState{};

	RE::NiPoint3 QuatRotate(const std::array<float, 4>& q, const RE::NiPoint3& v)
	{
		const RE::NiPoint3 u{ q[0], q[1], q[2] };
		const float w = q[3];
		const auto t = u.Cross(v) * 2.0f;
		return v + t * w + u.Cross(t);
	}

	RE::NiPoint3 RotateZ(const RE::NiPoint3& v, float a_yaw)
	{
		const float c = std::cos(a_yaw);
		const float s = std::sin(a_yaw);
		return { v.x * c - v.y * s, v.x * s + v.y * c, v.z };
	}

	// Skyrim camera local forward is +X, up is +Z.
	RE::NiQuaternion QuatFromForwardUp(const RE::NiPoint3& a_forward, const RE::NiPoint3& a_up)
	{
		RE::NiPoint3 x = a_forward;
		if (x.Length() < 1e-5f) x = { 1.0f, 0.0f, 0.0f };
		else x = x / x.Length();
		RE::NiPoint3 z = a_up - x * a_up.Dot(x);
		if (z.Length() < 1e-5f) z = { 0.0f, 0.0f, 1.0f };
		else z = z / z.Length();
		const RE::NiPoint3 y = z.Cross(x);

		const float m00 = x.x, m01 = y.x, m02 = z.x;
		const float m10 = x.y, m11 = y.y, m12 = z.y;
		const float m20 = x.z, m21 = y.z, m22 = z.z;
		const float trace = m00 + m11 + m22;
		RE::NiQuaternion q{};
		if (trace > 0.0f) {
			const float s = std::sqrt(trace + 1.0f) * 2.0f;
			q.w = 0.25f * s;
			q.x = (m21 - m12) / s;
			q.y = (m02 - m20) / s;
			q.z = (m10 - m01) / s;
		} else if (m00 > m11 && m00 > m22) {
			const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
			q.w = 0.5f * s;
			q.x = 0.25f * s;
			q.y = (m01 + m10) / s;
			q.z = (m02 + m20) / s;
		} else if (m11 > m22) {
			const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
			q.w = 0.5f * s;
			q.x = (m01 + m10) / s;
			q.y = 0.25f * s;
			q.z = (m12 + m21) / s;
		} else {
			const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
			q.w = 0.5f * s;
			q.x = (m02 + m20) / s;
			q.y = (m12 + m21) / s;
			q.z = 0.25f * s;
		}
		const float len = std::sqrt(q.w*q.w + q.x*q.x + q.y*q.y + q.z*q.z);
		if (len > 1e-6f) {
			q.w /= len; q.x /= len; q.y /= len; q.z /= len;
		}
		return q;
	}

	bool Executable(std::uintptr_t a_address) noexcept
	{
		MEMORY_BASIC_INFORMATION info{};
		return a_address && ::VirtualQuery(reinterpret_cast<const void*>(a_address), &info, sizeof(info)) &&
			info.State == MEM_COMMIT &&
			!(info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
			(info.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
	}

	RE::TESCameraState* FreeState()
	{
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!cam) return nullptr;
		auto* state = cam->cameraStates[RE::CameraStates::kFree].get();
		return state && state->id == RE::CameraStates::kFree ? state : nullptr;
	}

	// Re-assert ownership every frame. Camera-overhaul mods (Cinemacam,
	// Better Third Person...) or vanilla paths can switch the camera state or
	// retarget the camera between our ticks; without this the free-camera
	// pose we author is simply not queried anymore and the view drifts.
	void EnsureOwned(RE::Actor* a_dancer)
	{
		auto* cam = RE::PlayerCamera::GetSingleton();
		auto* freeState = FreeState();
		if (!cam || !freeState) return;
		if (cam->currentState.get() != freeState) {
			cam->SetState(freeState);
			spdlog::info("[VictoryEncore] camera state re-asserted (foreign SetState detected)");
		}
		if (a_dancer && cam->cameraTarget != a_dancer->GetHandle()) {
			cam->cameraTarget = a_dancer->GetHandle();
		}
	}

	void CameraRotationThunk(RE::TESCameraState* a_state, RE::NiQuaternion& a_out)
	{
		if (g_owned.load(std::memory_order_acquire) && a_state && a_state == FreeState()) {
			std::scoped_lock lock(g_poseLock);
			if (g_poseValid) {
				a_out = g_poseRot;
				return;
			}
		}
		if (g_originalRotation) g_originalRotation(a_state, a_out);
	}

	void CameraTranslationThunk(RE::TESCameraState* a_state, RE::NiPoint3& a_out)
	{
		if (g_owned.load(std::memory_order_acquire) && a_state && a_state == FreeState()) {
			std::scoped_lock lock(g_poseLock);
			if (g_poseValid) {
				a_out = g_posePos;
				return;
			}
		}
		if (g_originalTranslation) g_originalTranslation(a_state, a_out);
	}

	bool InstallHooks()
	{
		if (g_hooksInstalled.load(std::memory_order_acquire)) return true;
		auto* state = FreeState();
		if (!state) return false; // retried on the next ApplyPose

		auto** vtable = *reinterpret_cast<void***>(state);
		if (!vtable) return false;
		void* originals[2] = { vtable[kRotationSlot], vtable[kTranslationSlot] };
		for (const void* fn : originals) {
			if (!Executable(reinterpret_cast<std::uintptr_t>(fn))) {
				spdlog::error("[VictoryEncore] FreeCameraState vtable slot not executable");
				return false;
			}
		}
		void* ignored = nullptr;
		if (!VE::Platform::PatchSlot(&vtable[kRotationSlot],
				reinterpret_cast<void*>(&CameraRotationThunk), ignored)) {
			return false;
		}
		if (!VE::Platform::PatchSlot(&vtable[kTranslationSlot],
				reinterpret_cast<void*>(&CameraTranslationThunk), ignored)) {
			VE::Platform::PatchSlot(&vtable[kRotationSlot], originals[0], ignored);
			return false;
		}
		g_originalRotation = reinterpret_cast<GetRotFn>(originals[0]);
		g_originalTranslation = reinterpret_cast<GetTrnFn>(originals[1]);
		g_hooksInstalled.store(true, std::memory_order_release);
		spdlog::info("[VictoryEncore] FreeCameraState ownership hooks installed (slots {}/{})",
			kRotationSlot, kTranslationSlot);
		return true;
	}
}

namespace VE
{
	LDACameraController& LDACameraController::Get()
	{
		static LDACameraController instance;
		return instance;
	}

	bool LDACameraController::BeginOwnership()
	{
		if (g_owned.load(std::memory_order_acquire)) return true;
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!cam) return false;
		if (!InstallHooks()) return false;
		auto* freeState = FreeState();
		if (!freeState) return false;

		if (!g_saved) {
			g_saved = true;
			g_wasFreeCam = cam->IsInFreeCameraMode();
			g_savedFirstPerson = cam->IsInFirstPerson();
			g_savedFOV = cam->worldFOV;
			g_savedTarget = cam->cameraTarget;
			g_savedState = cam->currentState;
		}
		// LDA:R BeginInteractiveCamera: third person, target the dancer,
		// then switch the camera into the (hooked) free-camera state so the
		// engine reads our authored pose through vtable slots 4/5.
		cam->ForceThirdPerson();
		if (dancer) {
			cam->cameraTarget = dancer->GetHandle();
		}
		cam->SetState(freeState);
		g_owned.store(true, std::memory_order_release);
		spdlog::info("[VictoryEncore] camera ownership taken (SetState kFree, LDA:R model)");
		return true;
	}

	void LDACameraController::EndOwnership()
	{
		const bool owned = g_owned.exchange(false, std::memory_order_acq_rel);
		if (!owned && !g_saved) return;
		{
			std::scoped_lock lock(g_poseLock);
			g_poseValid = false;
		}
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cam->worldFOV = g_savedFOV;
			if (g_savedState) {
				cam->SetState(g_savedState.get());
			} else if (g_savedFirstPerson) {
				cam->ForceFirstPerson();
			} else {
				cam->ForceThirdPerson();
			}
			cam->cameraTarget = g_savedTarget;
			if (g_savedFirstPerson) cam->ForceFirstPerson();
		}
		g_savedState = nullptr;
		g_saved = false;
		spdlog::info("[VictoryEncore] camera ownership released");
	}

	void LDACameraController::ApplyPose(const RE::NiPoint3& a_worldPos,
		const RE::NiPoint3& a_forward, float a_fov)
	{
		if (!g_owned.load(std::memory_order_acquire)) {
			if (!BeginOwnership()) return;
		}
		EnsureOwned(dancer.get());
		{
			std	{
		std::scoped_lock lock(g_poseLock);
		g_posePos = a_worldPos;
		g_poseRot = QuatFromForwardUp(a_forward, { 0.0f, 0.0f, 1.0f });
		g_poseValid = true;
	}
	// Remember the live pose: LMB captures it for a seamless manual switch.
	lastPosePos = a_worldPos;
	lastForward = a_forward;
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			if (a_fov > 10.0f && a_fov < 130.0f) {
				cam->worldFOV = a_fov;
			}
		}
	}

	void LDACameraController::Start(const CameraTrack* a_track, RE::Actor* a_dancer)
	{
		if (!a_dancer) {
			return;
		}
		track = a_track && a_track->Valid() ? a_track : nullptr;
		dancer = RE::NiPointer<RE::Actor>{ a_dancer };
		anchorPos = a_dancer->GetPosition();
		anchorYaw = a_dancer->GetAngle().z;
		smoothPos = anchorPos;
		smoothYaw = anchorYaw;
		smoothInit = true;
		active = true;
		// Authored camera only: take ownership when the dance ships a track.
		// Without a track the independent IdleCinematicCamera decides whether
		// to take over, and the vanilla idle camera otherwise stays intact.
		if (track) {
			BeginOwnership();
			spdlog::info("[VictoryEncore] LDA camera started: track={} ({} samples)",
				track->Valid(), track->samples.size());
		} else {
			spdlog::info("[VictoryEncore] LDA camera: no authored track; idle cinematic module will decide");
		}
	}

	// Interactive scene camera: mouse buttons gate the mode.
	//   LMB -> engage manual control (freeze the automatic cinematic at its
	//          current pose and steer the camera directly)
	//   RMB -> resume the automatic cinematic (smooth glide back)
	// While manual, WASD moves along the camera's own forward/right and
	// R/F lift it. The old 3 s idle auto-resume is gone — RMB is explicit.
	void LDACameraController::UpdateManual(float a_delta)
	{
		if (!active) return;

		const bool lmb = Platform::IsKeyDown(VK_LBUTTON);
		const bool rmb = Platform::IsKeyDown(VK_RBUTTON);
		if (lmb && !lmbWasDown && !manualActive) {
			manualActive = true;
			returning = false;
			resumeOffset = { 0.0f, 0.0f, 0.0f };
			// Capture the pose currently on screen so the switch is seamless.
			manualPos = lastPosePos;
			manualFwd = lastForward;
			if (manualFwd.Length() < 1e-4f) manualFwd = { 1.0f, 0.0f, 0.0f };
			else manualFwd = manualFwd / manualFwd.Length();
			spdlog::info("[VictoryEncore] manual camera engaged (LMB)");
		}
		if (rmb && !rmbWasDown && manualActive) {
			manualActive = false;
			returning = true;
			// Start the glide from where the manual camera stands now.
			resumeOffset = manualPos - lastPosePos;
			spdlog::info("[VictoryEncore] automatic camera resumed (RMB)");
		}
		lmbWasDown = lmb;
		rmbWasDown = rmb;

		if (manualActive) {
			const bool w = Platform::IsKeyDown('W');
			const bool s = Platform::IsKeyDown('S');
			const bool a = Platform::IsKeyDown('A');
			const bool d = Platform::IsKeyDown('D');
			const bool up = Platform::IsKeyDown('R');
			const bool down = Platform::IsKeyDown('F');
			const RE::NiPoint3 right = RE::NiPoint3{ 0.0f, 0.0f, 1.0f }.Cross(manualFwd);
			RE::NiPoint3 dir{};
			if (w) dir = dir + manualFwd;
			if (s) dir = dir - manualFwd;
			if (d) dir = dir + right;
			if (a) dir = dir - right;
			if (up) dir.z += 1.0f;
			if (down) dir.z -= 1.0f;
			if (dir.Length() > 1e-4f) {
				dir = dir / dir.Length();
				constexpr float kManualSpeed = 260.0f; // units per second
				manualPos = manualPos + dir * (kManualSpeed * a_delta);
			}
			return;
		}
		if (returning) {
			const float decay = std::exp(-a_delta * 4.0f);
			resumeOffset = resumeOffset * decay;
			if (resumeOffset.Length() < 1.0f) {
				resumeOffset = { 0.0f, 0.0f, 0.0f };
				returning = false;
			}
		}
	}

	void LDACameraController::Update(float a_musicTime, float a_delta)
	{
		if (!active) {
			return;
		}
		auto* center = dancer.get();
		if (!center) {
			Stop();
			return;
		}

		// No authored track: the whole pose decision belongs to the
		// independent idle cinematic module (or to nothing at all).
		if (!track) {
			IdleCinematicCamera::Get().Update(center, a_delta);
			return;
		}

		// Keep the free-camera state authoritative even against camera mods.
		if (!g_owned.load(std::memory_order_acquire)) {
			if (!BeginOwnership()) return;
		}
		EnsureOwned(center);
		UpdateManual(a_delta);

		// Live follow: the anchor tracks the dancer every frame (root motion
		// in the choreography moves/turns the actor), exponentially smoothed
		// so the camera glides instead of teleporting. Yaw wraps at ±180°.
		const RE::NiPoint3 livePos = center->GetPosition();
		const float liveYaw = center->GetAngle().z;
		if (!smoothInit) {
			smoothPos = livePos;
			smoothYaw = liveYaw;
			smoothInit = true;
		} else {
			const float k = 1.0f - std::exp(-a_delta * 8.0f);
			smoothPos = smoothPos + (livePos - smoothPos) * k;
			float dyaw = liveYaw - smoothYaw;
			while (dyaw > kPi) dyaw -= 2.0f * kPi;
			while (dyaw < -kPi) dyaw += 2.0f * kPi;
			smoothYaw += dyaw * k;
		}
		anchorPos = smoothPos;
		anchorYaw = smoothYaw;

		RE::NiPoint3 worldPos{};
		RE::NiPoint3 forward{ 1.0f, 0.0f, 0.0f };
		const float fov = track->fov;

		if (manualActive) {
			// Manual mode: the automatic cinematic is frozen; the camera is
			// steered outright (UpdateManual already moved manualPos).
			worldPos = manualPos;
			forward = manualFwd;
		} else {
			std::array<float, 3> pos{};
			std::array<float, 4> rot{};
			if (track->Sample(a_musicTime, pos, rot)) {
				// Authored relative to the dancer's capture rig root (Z-up, +Y forward).
				const RE::NiPoint3 rel{ pos[0], pos[1], pos[2] + track->heightOffset };
				worldPos = anchorPos + RotateZ(rel, anchorYaw + track->yawDegrees * kDegToRad);
				forward = RotateZ(QuatRotate(rot, { 0.0f, 1.0f, 0.0f }),
					anchorYaw + track->yawDegrees * kDegToRad);
			}
			if (forward.Length() > 1e-4f) {
				forward = forward / forward.Length();
			}
			worldPos = worldPos + resumeOffset;
		}

		ApplyPose(worldPos, forward, fov);
	}

	void LDACameraController::Stop()
	{
		IdleCinematicCamera::Get().Reset();
		Restore();
		track = nullptr;
		dancer.reset();
		active = false;
		manualActive = false;
		lmbWasDown = false;
		rmbWasDown = false;
		returning = false;
		manualPos = { 0.0f, 0.0f, 0.0f };
		resumeOffset = { 0.0f, 0.0f, 0.0f };
	}

	// --- IdleCinematicCamera: independent module -------------------------------

	IdleCinematicCamera& IdleCinematicCamera::Get()
	{
		static IdleCinematicCamera instance;
		return instance;
	}

	void IdleCinematicCamera::Update(RE::Actor* a_dancer, float a_delta)
	{
		if (!a_dancer || a_dancer->IsDead()) {
			Reset();
			return;
		}
		const auto& cfg = Settings::Get();
		if (!cfg.idleCinematicCamera) {
			// Feature disabled: vanilla / Cinemacam idle camera stays untouched.
			Reset();
			return;
		}

		// Mouse-driven mode gates: LMB engages manual control, RMB resumes
		// the automatic cinematic. UpdateManual handles edges, WASD/R/F
		// movement and the resume glide.
		auto& controller = LDACameraController::Get();
		controller.UpdateManual(a_delta);

		if (controller.IsManual()) {
			// Manual mode: the controller owns the pose outright and the
			// orbit is suspended until RMB.
			controller.ApplyPose(controller.ManualPos(), controller.ManualFwd(), 70.0f);
			return;
		}

		idleTimer += a_delta;
		if (!orbiting) {
			if (idleTimer < 1.0f) {
				return; // small grace period before taking over
			}
			orbiting = true;
			orbitAngle = a_dancer->GetAngle().z + kPi;
			spdlog::info("[VictoryEncore] idle cinematic camera engaged (no authored track)");
		}

		orbitAngle += cfg.cameraOrbitSpeed * kDegToRad * a_delta;
		const auto base = a_dancer->GetPosition();
		const float radius = 230.0f;
		const RE::NiPoint3 worldPos{ base.x + std::cos(orbitAngle) * radius,
			base.y + std::sin(orbitAngle) * radius, base.z + 135.0f };
		const RE::NiPoint3 focus{ base.x, base.y, base.z + 105.0f };
		RE::NiPoint3 forward = focus - worldPos;
		if (forward.Length() > 1e-4f) {
			forward = forward / forward.Length();
		}
		// resumeOffset carries the smooth glide back from a manual session.
		controller.ApplyPose(worldPos + controller.ResumeOffset(), forward, 70.0f);
	}

	void IdleCinematicCamera::Reset()
	{
		if (orbiting) {
			orbiting = false;
			LDACameraController::Get().EndOwnership();
			spdlog::info("[VictoryEncore] idle cinematic camera released");
		}
		idleTimer = 0.0f;
	}

	void LDACameraController::Restore()
	{
		EndOwnership();
	}
}
