#include "PCH.h"

#include "LDACamera.h"
#include "Platform.h"
#include "SessionInputGate.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>

namespace
{
	constexpr float kPi = 3.14159265358979323846f;
	constexpr float kDeg2Rad = kPi / 180.0f;
	constexpr float kMaxPitch = 1.45f;          // ~83 degrees
	constexpr float kLookSensitivity = 0.0022f; // radians per mouse count
	constexpr float kMoveSpeed = 260.0f;        // units per second
	constexpr float kIdleHandbackSeconds = 5.0f;
	constexpr float kOrbitRadius = 300.0f;
	constexpr float kOrbitHeight = 62.0f;
	constexpr float kOrbitLookZ = 96.0f;
	constexpr float kOrbitSpeed = 0.42f;        // radians per second

	// LDA:R: FreeCameraState vtable slots 4 (GetRotation) and 5
	// (GetTranslation) are overridden while the session owns the camera.
	constexpr std::size_t kRotationSlot = 4;
	constexpr std::size_t kTranslationSlot = 5;

	using GetRotFn = void (*)(RE::TESCameraState*, RE::NiQuaternion&);
	using GetTrnFn = void (*)(RE::TESCameraState*, RE::NiPoint3&);

	std::atomic<bool> g_hooksInstalled{ false };
	std::atomic<bool> g_owned{ false };
	std::atomic<RE::TESCameraState*> g_freeState{ nullptr };
	GetRotFn g_originalRotation{ nullptr };
	GetTrnFn g_originalTranslation{ nullptr };

	std::mutex g_poseLock{};
	RE::NiPoint3     g_posePos{};
	RE::NiQuaternion g_poseRot{};
	bool             g_poseValid{ false };

	// Quaternion mapping between the engine's FreeCameraState rotation and
	// the Look convention (local +Y forward, +Z up). Measured once from a
	// known engine camera state; identity means the two coincide.
	RE::NiQuaternion g_calibration{};
	bool             g_calibrated{ false };

	bool g_saved{ false };
	bool g_savedFirstPerson{ false };
	float g_savedFOV{ 0.0f };
	bool g_savedAllowAutoVanity{ true };
	float g_savedIdleTimer{ 0.0f };
	RE::ActorHandle g_savedTarget{};
	RE::BSTSmartPointer<RE::TESCameraState> g_savedState{};

	// --- quaternion helpers (x, y, z, w) ---
	RE::NiQuaternion QuatIdentity()
	{
		RE::NiQuaternion q{};
		q.w = 1.0f;
		return q;
	}

	RE::NiQuaternion QuatUnit(const RE::NiQuaternion& a_q)
	{
		const float len = std::sqrt(a_q.x * a_q.x + a_q.y * a_q.y + a_q.z * a_q.z + a_q.w * a_q.w);
		if (len < 1e-6f) return QuatIdentity();
		RE::NiQuaternion q{};
		q.x = a_q.x / len;
		q.y = a_q.y / len;
		q.z = a_q.z / len;
		q.w = a_q.w / len;
		return q;
	}

	RE::NiQuaternion QuatMul(const RE::NiQuaternion& a, const RE::NiQuaternion& b)
	{
		RE::NiQuaternion r{};
		r.w = a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z;
		r.x = a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y;
		r.y = a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x;
		r.z = a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w;
		return r;
	}

	RE::NiQuaternion QuatInv(const RE::NiQuaternion& a_q)
	{
		RE::NiQuaternion r{};
		r.x = -a_q.x;
		r.y = -a_q.y;
		r.z = -a_q.z;
		r.w = a_q.w;
		return r;
	}

	RE::NiPoint3 RotateByQuat(const RE::NiQuaternion& q, const RE::NiPoint3& v)
	{
		const RE::NiPoint3 u{ q.x, q.y, q.z };
		const RE::NiPoint3 uv = u.Cross(v);
		const RE::NiPoint3 uuv = u.Cross(uv);
		return v + uv * (2.0f * q.w) + uuv * 2.0f;
	}

	RE::NiPoint3 Norm(const RE::NiPoint3& a_v)
	{
		const float len = a_v.Length();
		if (len < 1e-5f) return { 0.0f, 0.0f, 0.0f };
		return a_v / len;
	}

	RE::NiQuaternion YawQuat(float a_radians)
	{
		RE::NiQuaternion q{};
		q.z = std::sin(a_radians * 0.5f);
		q.w = std::cos(a_radians * 0.5f);
		return q;
	}

	// Rotation matrix (columns c0, c1, c2) -> unit quaternion.
	RE::NiQuaternion QuatFromColumns(const RE::NiPoint3& c0, const RE::NiPoint3& c1, const RE::NiPoint3& c2)
	{
		const float m00 = c0.x, m01 = c1.x, m02 = c2.x;
		const float m10 = c0.y, m11 = c1.y, m12 = c2.y;
		const float m20 = c0.z, m21 = c1.z, m22 = c2.z;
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
			q.w = (m21 - m12) / s;
			q.x = 0.25f * s;
			q.y = (m01 + m10) / s;
			q.z = (m02 + m20) / s;
		} else if (m11 > m22) {
			const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
			q.w = (m02 - m20) / s;
			q.x = (m01 + m10) / s;
			q.y = 0.25f * s;
			q.z = (m12 + m21) / s;
		} else {
			const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
			q.w = (m10 - m01) / s;
			q.x = (m02 + m20) / s;
			q.y = (m12 + m21) / s;
			q.z = 0.25f * s;
		}
		return QuatUnit(q);
	}

	// LDA:R Look(): right-handed frame, local +Y looks forward, +Z is up.
	RE::NiQuaternion LookQuat(const RE::NiPoint3& a_forward, const RE::NiPoint3& a_up)
	{
		const RE::NiPoint3 f = Norm(a_forward);
		RE::NiPoint3 r = Norm(f.Cross(a_up));
		if (r.Length() < 0.5f) {
			// forward parallel to up: pick any perpendicular axis
			r = Norm(f.Cross(RE::NiPoint3{ 0.0f, 1.0f, 0.0f }));
			if (r.Length() < 0.5f) r = Norm(f.Cross(RE::NiPoint3{ 1.0f, 0.0f, 0.0f }));
		}
		const RE::NiPoint3 u = r.Cross(f);
		return QuatFromColumns(r, f, u);
	}

	// Skyrim heading: yaw 0 faces +Y, yaw increases turning right.
	RE::NiPoint3 ForwardFromYawPitch(float a_yaw, float a_pitch)
	{
		const float cp = std::cos(a_pitch);
		return RE::NiPoint3{ std::sin(a_yaw) * cp, std::cos(a_yaw) * cp, std::sin(a_pitch) };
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
		auto* cached = g_freeState.load(std::memory_order_acquire);
		if (cached) return cached;
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!cam) return nullptr;
		auto* state = cam->cameraStates[RE::CameraStates::kFree].get();
		if (!state || state->id != RE::CameraStates::kFree) return nullptr;
		g_freeState.store(state, std::memory_order_release);
		return state;
	}

	void EnsureOwned()
	{
		auto* cam = RE::PlayerCamera::GetSingleton();
		auto* freeState = FreeState();
		if (!cam || !freeState) return;
		if (cam->currentState.get() != freeState) {
			spdlog::debug("[VictoryEncore] showcase camera re-asserts FreeCameraState");
			cam->SetState(freeState);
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
		if (!state) {
			spdlog::error("[VictoryEncore] FreeCameraState unavailable; camera hooks not installed");
			return false;
		}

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

	// Measures the fixed mapping between the engine's camera-state rotation
	// quaternion and the Look convention (local +Y forward, +Z up).
	//
	// The engine renders a camera state rotation q by applying the quaternion's
	// rotation matrix to the camera local frame. In the third-person state the
	// camera is known to look at its target, so the world direction toward the
	// target identifies which local axis is "forward" and world up identifies
	// "up". From that the calibration quaternion K (q_engine = lookDir * K) is
	// exact for every camera state, including FreeCameraState.
	RE::NiQuaternion MeasureCalibration()
	{
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!cam || !cam->currentState) {
			spdlog::warn("[VictoryEncore] camera calibration unavailable (no camera state); "
			             "assuming Look convention");
			return QuatIdentity();
		}
		auto* st = cam->currentState.get();
		RE::NiPoint3 camPos{};
		RE::NiQuaternion q{};
		st->GetTranslation(camPos);
		st->GetRotation(q);

		RE::NiPoint3 fExp{};
		float minForward = 0.55f;
		if (st->id == RE::CameraStates::kThirdPerson) {
			RE::Actor* target = cam->cameraTarget.get().get();
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!target || target->IsDead()) target = player;
			if (!target) return QuatIdentity();
			RE::NiPoint3 aim = target->GetPosition();
			aim.z += 104.0f;
			fExp = Norm(aim - camPos);
		} else if (st->id == RE::CameraStates::kFirstPerson) {
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player) return QuatIdentity();
			const float yaw = player->GetAngleZ();
			fExp = RE::NiPoint3{ std::sin(yaw), std::cos(yaw), 0.0f };
			minForward = 0.80f;
		} else {
			spdlog::info("[VictoryEncore] camera calibration skipped (state id={}); "
			             "assuming Look convention", static_cast<int>(st->id));
			return QuatIdentity();
		}
		if (fExp.Length() < 0.5f) return QuatIdentity();

		const RE::NiPoint3 axes[3] = {
			RotateByQuat(q, RE::NiPoint3{ 1.0f, 0.0f, 0.0f }),
			RotateByQuat(q, RE::NiPoint3{ 0.0f, 1.0f, 0.0f }),
			RotateByQuat(q, RE::NiPoint3{ 0.0f, 0.0f, 1.0f }),
		};
		int bestI = -1;
		float bestSign = 1.0f;
		float bestDot = -2.0f;
		for (int i = 0; i < 3; ++i) {
			for (const float s : { 1.0f, -1.0f }) {
				const float d = (axes[i] * s).Dot(fExp);
				if (d > bestDot) {
					bestDot = d;
					bestI = i;
					bestSign = s;
				}
			}
		}
		if (bestI < 0 || bestDot < minForward) {
			spdlog::warn("[VictoryEncore] camera calibration failed (state id={} bestDot={:.2f}); "
			             "assuming Look convention", static_cast<int>(st->id), bestDot);
			return QuatIdentity();
		}
		int upI = -1;
		float upSign = 1.0f;
		float bestUp = -2.0f;
		for (int i = 0; i < 3; ++i) {
			if (i == bestI) continue;
			for (const float s : { 1.0f, -1.0f }) {
				const float d = (axes[i] * s).z;
				if (d > bestUp) {
					bestUp = d;
					upI = i;
					upSign = s;
				}
			}
		}
		if (upI < 0 || bestUp < 0.3f) {
			spdlog::warn("[VictoryEncore] camera calibration failed (no stable up axis, bestUp={:.2f}); "
			             "assuming Look convention", bestUp);
			return QuatIdentity();
		}
		const RE::NiPoint3 fAct = axes[bestI] * bestSign;
		const RE::NiPoint3 uAct = axes[upI] * upSign;
		const RE::NiQuaternion basis = LookQuat(fAct, uAct);
		const RE::NiQuaternion k = QuatUnit(QuatMul(QuatInv(basis), q));
		spdlog::info("[VictoryEncore] camera calibration measured: state={} fwdAxis={}{} upAxis={}{} "
		             "dot={:.2f} K=({:.3f},{:.3f},{:.3f},{:.3f})",
			static_cast<int>(st->id), static_cast<char>('X' + bestI), bestSign > 0 ? "+" : "-",
			static_cast<char>('X' + upI), upSign > 0 ? "+" : "-", bestDot, k.x, k.y, k.z, k.w);
		return k;
	}

	// --- Cinemacam camera hand-off (optional interop) ---
	constexpr const char* kBorrowName = "VictoryEncore";
	using HandOffFn = bool (*)(const char*);

	HandOffFn g_cmRequest{ nullptr };
	HandOffFn g_cmRelease{ nullptr };
	bool      g_cmResolved{ false };
	bool      g_cmHeld{ false };

	void ResolveCinemacam()
	{
		if (g_cmResolved) return;
		g_cmResolved = true;
		HMODULE mod = ::GetModuleHandleW(L"Cinemacam.dll");
		if (!mod) return;
		g_cmRequest = reinterpret_cast<HandOffFn>(::GetProcAddress(mod, "Cinemacam_RequestCamera"));
		g_cmRelease = reinterpret_cast<HandOffFn>(::GetProcAddress(mod, "Cinemacam_ReleaseCamera"));
		if (g_cmRequest || g_cmRelease) {
			spdlog::info("[VictoryEncore] Cinemacam hand-off API found (request={} release={})",
				g_cmRequest != nullptr, g_cmRelease != nullptr);
		}
	}

	void BorrowCameraFromCinemacam()
	{
		ResolveCinemacam();
		if (g_cmHeld) return;
		if (!g_cmRequest) return;
		const bool ok = g_cmRequest(kBorrowName);
		g_cmHeld = true;
		spdlog::info("[VictoryEncore] Cinemacam_RequestCamera('{}') -> {}", kBorrowName, ok);
	}

	void ReleaseCameraToCinemacam()
	{
		if (!g_cmHeld) return;
		g_cmHeld = false;
		if (!g_cmRelease) return;
		const bool ok = g_cmRelease(kBorrowName);
		spdlog::info("[VictoryEncore] Cinemacam_ReleaseCamera('{}') -> {}", kBorrowName, ok);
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
			g_savedFirstPerson = cam->IsInFirstPerson();
			g_savedFOV = cam->worldFOV;
			g_savedTarget = cam->cameraTarget;
			g_savedState = cam->currentState;
			g_savedAllowAutoVanity = cam->allowAutoVanityMode;
			g_savedIdleTimer = cam->idleTimer;
		}
		cam->ForceThirdPerson();
		if (auto* player = RE::PlayerCharacter::GetSingleton()) {
			cam->cameraTarget = player->GetHandle();
		}
		// Keep the vanilla idle (auto-vanity) camera out of the shot while the
		// showcase camera owns it.
		cam->allowAutoVanityMode = false;
		cam->idleTimer = 0.0f;
		cam->SetState(freeState);
		g_owned.store(true, std::memory_order_release);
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
			if (g_savedFOV > 10.0f && g_savedFOV < 130.0f) cam->worldFOV = g_savedFOV;
			if (g_savedState) {
				cam->SetState(g_savedState.get());
			} else if (g_savedFirstPerson) {
				cam->ForceFirstPerson();
			} else {
				cam->ForceThirdPerson();
			}
			cam->cameraTarget = g_savedTarget;
			cam->allowAutoVanityMode = g_savedAllowAutoVanity;
			cam->idleTimer = g_savedIdleTimer;
			if (g_savedFirstPerson) cam->ForceFirstPerson();
		}
		g_savedState = nullptr;
		g_saved = false;
	}

	void LDACameraController::ApplyPose(const RE::NiPoint3& a_worldPos,
		const RE::NiQuaternion& a_lookDir, float a_fov)
	{
		if (!g_owned.load(std::memory_order_acquire)) {
			if (!BeginOwnership()) return;
		}
		EnsureOwned();
		const RE::NiQuaternion rot = QuatUnit(QuatMul(a_lookDir, g_calibration));
		{
			std::scoped_lock lock(g_poseLock);
			g_posePos = a_worldPos;
			g_poseRot = rot;
			g_poseValid = true;
		}
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			if (a_fov > 10.0f && a_fov < 130.0f) cam->worldFOV = a_fov;
		}
	}

	void LDACameraController::Start(RE::Actor* a_subject, const CameraTrack* a_track)
	{
		if (active) {
			// Already running: just refresh the subject / track.
			if (a_subject) subject = RE::NiPointer<RE::Actor>{ a_subject };
			if (a_track && a_track->Valid()) presetTrack = *a_track;
			return;
		}
		if (!a_subject) a_subject = RE::PlayerCharacter::GetSingleton();
		if (!a_subject) return;
		subject = RE::NiPointer<RE::Actor>{ a_subject };
		presetTrack = (a_track && a_track->Valid()) ? *a_track : CameraTrack{};

		if (!g_calibrated) {
			g_calibration = MeasureCalibration();
			g_calibrated = true;
		}

		active = true;
		freeActive = false;
		idleTimer = 0.0f;

		BorrowCameraFromCinemacam();
		BeginOwnership();

		spdlog::info("[VictoryEncore] showcase camera started: subject='{}' preset={} "
		             "samples={} duration={:.2f}s fov={:.0f} (mouse = free camera, WASD = move, "
		             "idle {:.0f}s -> back to preset)",
			a_subject->GetName(), presetTrack.Valid(), presetTrack.samples.size(),
			presetTrack.duration, presetTrack.fov, kIdleHandbackSeconds);
	}

	bool LDACameraController::ComputeShowcasePose(float a_time, RE::NiPoint3& a_pos,
		RE::NiQuaternion& a_lookDir, float& a_fov) const
	{
		RE::Actor* actor = subject.get();
		if (!actor || actor->IsDead()) actor = RE::PlayerCharacter::GetSingleton();
		if (!actor) return false;

		const RE::NiPoint3 stage = actor->GetPosition();
		const RE::NiQuaternion stageRot = YawQuat(-actor->GetAngleZ());

		if (presetTrack.Valid()) {
			std::array<float, 3> p{};
			std::array<float, 4> r{};
			if (presetTrack.Sample(a_time, p, r)) {
				RE::NiQuaternion q{};
				q.x = r[0];
				q.y = r[1];
				q.z = r[2];
				q.w = r[3];
				const RE::NiQuaternion sampleYaw = YawQuat(presetTrack.yawDegrees * kDeg2Rad);
				q = QuatUnit(QuatMul(q, sampleYaw));

				RE::NiPoint3 fwdAxis{ 0.0f, 1.0f, 0.0f };
				if (presetTrack.forward == "+X") fwdAxis = { 1.0f, 0.0f, 0.0f };
				else if (presetTrack.forward == "-X") fwdAxis = { -1.0f, 0.0f, 0.0f };
				else if (presetTrack.forward == "-Y") fwdAxis = { 0.0f, -1.0f, 0.0f };
				else if (presetTrack.forward == "+Z") fwdAxis = { 0.0f, 0.0f, 1.0f };
				else if (presetTrack.forward == "-Z") fwdAxis = { 0.0f, 0.0f, -1.0f };

				const RE::NiPoint3 f = RotateByQuat(q, fwdAxis);
				RE::NiPoint3 up = RotateByQuat(q, RE::NiPoint3{ 0.0f, 0.0f, 1.0f });
				if (std::abs(Norm(f).Dot(Norm(up))) > 0.99f) {
					up = RotateByQuat(q, RE::NiPoint3{ 0.0f, 1.0f, 0.0f });
				}
				const RE::NiQuaternion localLook = LookQuat(f, up);
				// Sample coordinates are stage-local (Skyrim Z-up, recorded
				// relative to the dancer); rotate into the dancer's current yaw.
				a_pos = stage + RotateByQuat(stageRot, RE::NiPoint3{ p[0], p[1], p[2] });
				a_pos.z += presetTrack.heightOffset;
				a_lookDir = QuatUnit(QuatMul(stageRot, localLook));
				const float fov = presetTrack.fov;
				a_fov = (fov > 15.0f && fov < 120.0f) ? fov : 60.0f;
				return true;
			}
		}

		// Orbit fallback: slow cinematic circle in front of the dancer, always
		// framing the dancer's centre.
		const float yaw = actor->GetAngleZ();
		const float ang = yaw + a_time * kOrbitSpeed;
		const RE::NiPoint3 center{ stage.x, stage.y, stage.z + kOrbitLookZ };
		a_pos = RE::NiPoint3{ stage.x + std::sin(ang) * kOrbitRadius,
			stage.y + std::cos(ang) * kOrbitRadius, stage.z + kOrbitHeight };
		a_lookDir = LookQuat(center - a_pos, RE::NiPoint3{ 0.0f, 0.0f, 1.0f });
		a_fov = 60.0f;
		return true;
	}

	void LDACameraController::EnterFreeFromPreset(const RE::NiQuaternion& a_lookDir,
		const RE::NiPoint3& a_pos, float a_fov)
	{
		const RE::NiPoint3 fwd = RotateByQuat(a_lookDir, RE::NiPoint3{ 0.0f, 1.0f, 0.0f });
		yaw = std::atan2(fwd.x, fwd.y);
		pitch = std::asin((std::clamp)(Norm(fwd).z, -1.0f, 1.0f));
		freePos = a_pos;
		fov = a_fov;
		freeActive = true;
		idleTimer = 0.0f;
	}

	void LDACameraController::PublishFree()
	{
		const RE::NiQuaternion look = LookQuat(ForwardFromYawPitch(yaw, pitch), RE::NiPoint3{ 0.0f, 0.0f, 1.0f });
		ApplyPose(freePos, look, fov);
	}

	void LDACameraController::Update(float a_delta, float a_musicTime)
	{
		if (!active) return;

		auto* ui = RE::UI::GetSingleton();
		const bool menuOpen = ui && ui->IsShowingMenus();

		float dx = 0.0f, dy = 0.0f;
		SessionInputGate::Get().TakeMouseDelta(dx, dy);
		if (menuOpen) { dx = 0.0f; dy = 0.0f; }

		const bool rise = !menuOpen && Platform::IsKeyDown('W');
		const bool descend = !menuOpen && Platform::IsKeyDown('S');
		const bool left = !menuOpen && Platform::IsKeyDown('A');
		const bool right = !menuOpen && Platform::IsKeyDown('D');
		const bool hasInput = (std::abs(dx) > 0.01f || std::abs(dy) > 0.01f ||
			rise || descend || left || right);

		const auto applyInput = [&]() {
			yaw += dx * kLookSensitivity;
			pitch = (std::clamp)(pitch + dy * kLookSensitivity, -kMaxPitch, kMaxPitch);
			if (yaw > kPi) yaw -= 2.0f * kPi;
			if (yaw < -kPi) yaw += 2.0f * kPi;
			if (rise || descend || left || right) {
				const float cy = std::cos(yaw);
				const float sy = std::sin(yaw);
				RE::NiPoint3 move{};
				if (rise) move.z += 1.0f;
				if (descend) move.z -= 1.0f;
				if (right) { move.x += cy; move.y -= sy; }
				if (left) { move.x -= cy; move.y += sy; }
				const float len = move.Length();
				if (len > 1e-4f) freePos = freePos + (move / len) * (kMoveSpeed * a_delta);
			}
		};

		if (freeActive) {
			if (hasInput) {
				idleTimer = 0.0f;
				applyInput();
				PublishFree();
				return;
			}
			idleTimer += a_delta;
			if (idleTimer < kIdleHandbackSeconds) {
				PublishFree();
				return;
			}
			// 5 s without camera input: the preset showcase camera takes the
			// shot back (cinematic camera replaces manual control).
			freeActive = false;
			idleTimer = 0.0f;
			spdlog::info("[VictoryEncore] free camera idle {:.0f}s: handed back to preset showcase camera",
				kIdleHandbackSeconds);
		}

		RE::NiPoint3 pos{};
		RE::NiQuaternion look = QuatIdentity();
		float poseFov = 60.0f;
		if (!ComputeShowcasePose(a_musicTime, pos, look, poseFov)) return;

		if (hasInput) {
			// Any camera input takes manual control from the current pose.
			EnterFreeFromPreset(look, pos, poseFov);
			applyInput();
			PublishFree();
			spdlog::info("[VictoryEncore] free camera engaged by camera input");
			return;
		}
		ApplyPose(pos, look, poseFov);
	}

	void LDACameraController::Stop()
	{
		EndOwnership();
		ReleaseCameraToCinemacam();
		if (active) {
			spdlog::info("[VictoryEncore] showcase camera stopped");
		}
		active = false;
		freeActive = false;
		idleTimer = 0.0f;
		freePos = {};
		yaw = 0.0f;
		pitch = 0.0f;
		fov = 60.0f;
		subject = nullptr;
		presetTrack = CameraTrack{};
	}
}
