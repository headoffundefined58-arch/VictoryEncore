#include "PCH.h"

#include "LDACamera.h"
#include "Platform.h"
#include "SessionInputGate.h"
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
	constexpr float kMaxPitch = 1.45f;          // ~83 degrees
	constexpr float kLookSensitivity = 0.0022f; // radians per mouse count
	constexpr float kMoveSpeed = 260.0f;        // units per second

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
	bool g_savedFirstPerson{ false };
	float g_savedFOV{ 0.0f };
	RE::ActorHandle g_savedTarget{};
	RE::BSTSmartPointer<RE::TESCameraState> g_savedState{};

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
		const float len = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
		if (len > 1e-6f) {
			q.w /= len; q.x /= len; q.y /= len; q.z /= len;
		}
		return q;
	}

	RE::NiPoint3 RotateByQuat(const RE::NiQuaternion& q, const RE::NiPoint3& v)
	{
		// v' = v + 2w(qv x v) + 2 qv x (qv x v)
		const RE::NiPoint3 u{ q.x, q.y, q.z };
		const RE::NiPoint3 uv = u.Cross(v);
		const RE::NiPoint3 uuv = u.Cross(uv);
		return v + uv * (2.0f * q.w) + uuv * 2.0f;
	}

	// Skyrim heading convention: yaw 0 faces +Y, yaw increases turning right;
	// horizontal forward = (sin(yaw), cos(yaw)).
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
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!cam) return nullptr;
		auto* state = cam->cameraStates[RE::CameraStates::kFree].get();
		return state && state->id == RE::CameraStates::kFree ? state : nullptr;
	}

	// Re-assert ownership against camera-overhaul mods (Cinemacam, Better
	// Third Person...) or vanilla paths that switch the camera state.
	void EnsureOwned()
	{
		auto* cam = RE::PlayerCamera::GetSingleton();
		auto* freeState = FreeState();
		if (!cam || !freeState) return;
		if (cam->currentState.get() != freeState) {
			cam->SetState(freeState);
			spdlog::info("[VictoryEncore] camera state re-asserted (foreign SetState detected)");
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
			g_savedFirstPerson = cam->IsInFirstPerson();
			g_savedFOV = cam->worldFOV;
			g_savedTarget = cam->cameraTarget;
			g_savedState = cam->currentState;
		}
		// Third person + hooked free-camera state. The pose is authored by
		// the free camera (mouse look + WASD position), never auto-aimed.
		cam->ForceThirdPerson();
		if (auto* player = RE::PlayerCharacter::GetSingleton()) {
			cam->cameraTarget = player->GetHandle();
		}
		cam->SetState(freeState);
		g_owned.store(true, std::memory_order_release);
		spdlog::info("[VictoryEncore] camera ownership taken (SetState kFree, free camera)");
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
		EnsureOwned();
		{
			std::scoped_lock lock(g_poseLock);
			g_posePos = a_worldPos;
			g_poseRot = QuatFromForwardUp(a_forward, { 0.0f, 0.0f, 1.0f });
			g_poseValid = true;
		}
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			if (a_fov > 10.0f && a_fov < 130.0f) {
				cam->worldFOV = a_fov;
			}
		}
	}

	// Default free camera: takes over at the engine's current default pose.
	// From then on the camera is completely free — mouse turns the view,
	// WASD moves the position. No dance-preset track, no orbit, no actor
	// lock, and nothing auto-faces a dancer.
	void LDACameraController::StartFreeCamera()
	{
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!cam) return;
		RE::NiPoint3 pos{};
		RE::NiQuaternion rot{};
		if (cam->currentState) {
			cam->currentState->GetTranslation(pos);
			cam->currentState->GetRotation(rot);
		}
		if (pos.x == 0.0f && pos.y == 0.0f && pos.z == 0.0f) {
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				pos = player->GetPosition();
				pos.z += 120.0f;
			}
		}
		const RE::NiPoint3 fwd = RotateByQuat(rot, RE::NiPoint3{ 1.0f, 0.0f, 0.0f });
		freePos = pos;
		yaw = std::atan2(fwd.x, fwd.y);
		pitch = std::asin((std::clamp)(fwd.z, -1.0f, 1.0f));
		fov = (cam->worldFOV > 10.0f && cam->worldFOV < 130.0f) ? cam->worldFOV : 70.0f;
		active = true;
		float dx = 0.0f, dy = 0.0f;
		SessionInputGate::Get().TakeMouseDelta(dx, dy); // drop stale look input
		BeginOwnership();
		ApplyPose(freePos, ForwardFromYawPitch(yaw, pitch), fov);
		spdlog::info("[VictoryEncore] free camera started: pos=({:.0f}, {:.0f}, {:.0f}) "
		             "yaw={:.1f} pitch={:.1f} (mouse = look, WASD = move position)",
			freePos.x, freePos.y, freePos.z, yaw / kDegToRad, pitch / kDegToRad);
	}

	// Free-camera update:
	//   Mouse   : turns the view (yaw / pitch); the only thing that rotates it.
	//   W / S   : move camera up / down
	//   A / D   : move camera left / right (camera-relative, no view change)
	// Q / E have no function.
	void LDACameraController::Update(float a_delta)
	{
		if (!active) return;
		if (!g_owned.load(std::memory_order_acquire)) {
			if (!BeginOwnership()) return;
		}
		EnsureOwned();

		// Ignore camera input while an in-game menu is open (free cursor).
		auto* ui = RE::UI::GetSingleton();
		const bool menuOpen = ui && ui->IsShowingMenus();

		float dx = 0.0f, dy = 0.0f;
		SessionInputGate::Get().TakeMouseDelta(dx, dy);
		if (menuOpen) {
			dx = 0.0f;
			dy = 0.0f;
		}
		yaw += dx * kLookSensitivity;
		pitch = (std::clamp)(pitch + dy * kLookSensitivity, -kMaxPitch, kMaxPitch);
		if (yaw > kPi) yaw -= 2.0f * kPi;
		if (yaw < -kPi) yaw += 2.0f * kPi;

		const bool rise = !menuOpen && Platform::IsKeyDown('W');
		const bool descend = !menuOpen && Platform::IsKeyDown('S');
		const bool left = !menuOpen && Platform::IsKeyDown('A');
		const bool right = !menuOpen && Platform::IsKeyDown('D');
		if (rise || descend || left || right) {
			// Horizontal right vector for the current heading: facing is
			// (sin yaw, cos yaw), so right is (cos yaw, -sin yaw).
			const float cy = std::cos(yaw);
			const float sy = std::sin(yaw);
			RE::NiPoint3 move{};
			if (rise) move.z += 1.0f;
			if (descend) move.z -= 1.0f;
			if (right) { move.x += cy; move.y -= sy; }
			if (left) { move.x -= cy; move.y += sy; }
			const float len = move.Length();
			if (len > 1e-4f) {
				move = move / len;
				freePos = freePos + move * (kMoveSpeed * a_delta);
			}
		}
		ApplyPose(freePos, ForwardFromYawPitch(yaw, pitch), fov);
	}

	void LDACameraController::Stop()
	{
		Restore();
		active = false;
		freePos = {};
		yaw = 0.0f;
		pitch = 0.0f;
	}

	void LDACameraController::Restore()
	{
		EndOwnership();
	}
}
