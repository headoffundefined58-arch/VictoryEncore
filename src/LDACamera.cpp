#include "PCH.h"

#include "LDACamera.h"
#include "Platform.h"

#include <algorithm>
#include <cmath>

namespace
{
	constexpr float kPi = 3.14159265358979323846f;
	constexpr float kDegToRad = kPi / 180.0f;
	constexpr float kManualSpeed = 260.0f; // units / second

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
		const float len = std::sqrt(q.w*q.w + q.x*q.x + q.y*q.y + q.z*q.z);
		if (len > 1e-6f) {
			q.w /= len; q.x /= len; q.y /= len; q.z /= len;
		}
		return q;
	}
}

namespace VE
{
	LDACameraController& LDACameraController::Get()
	{
		static LDACameraController instance;
		return instance;
	}

	void LDACameraController::ApplyPose(RE::Actor* a_focus,
		const RE::NiPoint3& a_worldPos, const RE::NiPoint3& a_forward, float a_fov)
	{
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!cam || !a_focus) {
			return;
		}
		auto* state = cam->currentState.get();
		if (!state || state->id != RE::CameraState::kThirdPerson) {
			cam->ForceThirdPerson();
			state = cam->currentState.get();
		}
		auto* tps = state ? static_cast<RE::ThirdPersonState*>(state) : nullptr;
		if (!tps) {
			return;
		}
		const auto base = a_focus->GetPosition();
		const RE::NiPoint3 focus{ base.x, base.y, base.z + 105.0f };
		tps->translation = a_worldPos - focus;
		tps->rotation = QuatFromForwardUp(a_forward, { 0.0f, 0.0f, 1.0f });
		const float yaw = std::atan2(a_forward.y, a_forward.x);
		tps->currentYaw = yaw;
		tps->targetYaw = yaw;
		if (a_fov > 10.0f && a_fov < 130.0f) {
			cam->worldFOV = a_fov;
		}
	}

	void LDACameraController::Restore()
	{
		if (!saved) {
			return;
		}
		if (auto* cam = RE::PlayerCamera::GetSingleton()) {
			cam->worldFOV = savedFOV;
			cam->cameraTarget = savedTarget;
			if (auto* state = cam->currentState.get();
				state && state->id == RE::CameraState::kThirdPerson) {
				auto* tps = static_cast<RE::ThirdPersonState*>(state);
				tps->translation = savedTranslation;
				tps->rotation = savedRotation;
				tps->currentYaw = std::atan2(savedRotation.y, savedRotation.w) * 2.0f;
				tps->targetYaw = tps->currentYaw;
			}
			if (savedFirstPerson) {
				cam->ForceFirstPerson();
			}
		}
		saved = false;
	}

	void LDACameraController::Start(const CameraTrack* a_track, RE::Actor* a_dancer,
		float a_idleTimeout, float a_orbitSpeed)
	{
		Stop();
		if (!a_dancer) {
			return;
		}
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!cam) {
			return;
		}
		if (!saved) {
			saved = true;
			savedFirstPerson = cam->IsInFirstPerson();
			savedFOV = cam->worldFOV;
			savedTarget = cam->cameraTarget;
			if (auto* state = cam->currentState.get();
				state && state->id == RE::CameraState::kThirdPerson) {
				auto* tps = static_cast<RE::ThirdPersonState*>(state);
				savedTranslation = tps->translation;
				savedRotation = tps->rotation;
			}
		}
		track = a_track;
		dancer = RE::NiPointer<RE::Actor>{ a_dancer };
		anchorPos = a_dancer->GetPosition();
		anchorYaw = a_dancer->GetAngle().z;
		idleTimeout = std::max(0.5f, a_idleTimeout);
		orbitSpeed = std::max(1.0f, a_orbitSpeed);
		idleTimer = 0.0f;
		orbitAngle = anchorYaw + kPi;
		manualOffset = { 0.0f, 0.0f, 0.0f };
		manual = false;
		returning = false;
		active = true;
		cam->cameraTarget = a_dancer->GetHandle();
		cam->ForceThirdPerson();
		spdlog::info("[VictoryEncore] LDA camera started: track={} ({} samples), idleTimeout={:.1f}s",
			track && track->Valid(), track ? track->samples.size() : 0, idleTimeout);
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

		const bool w = Platform::IsKeyDown(VK_W);
		const bool s = Platform::IsKeyDown(VK_S);
		const bool a = Platform::IsKeyDown(VK_A);
		const bool d = Platform::IsKeyDown(VK_D);
		const bool anyWasd = w || s || a || d;

		if (anyWasd) {
			manual = true;
			returning = false;
			idleTimer = 0.0f;
			const RE::NiPoint3 fwd = lastForward;
			const RE::NiPoint3 right = RE::NiPoint3{ 0.0f, 0.0f, 1.0f }.Cross(fwd);
			RE::NiPoint3 dir{};
			if (w) dir = dir + fwd;
			if (s) dir = dir - fwd;
			if (d) dir = dir + right;
			if (a) dir = dir - right;
			if (dir.Length() > 1e-4f) {
				dir = dir / dir.Length();
				manualOffset = manualOffset + dir * (kManualSpeed * a_delta);
			}
		} else if (manual) {
			idleTimer += a_delta;
			if (idleTimer >= idleTimeout) {
				manual = false;
				returning = true;
				idleTimer = 0.0f;
				spdlog::info("[VictoryEncore] manual camera idle; returning to dance default");
			}
		}

		if (returning) {
			const float decay = std::exp(-a_delta * 4.0f);
			manualOffset = manualOffset * decay;
			if (manualOffset.Length() < 1.0f) {
				manualOffset = { 0.0f, 0.0f, 0.0f };
				returning = false;
			}
		}

		RE::NiPoint3 worldPos{};
		RE::NiPoint3 forward{ 1.0f, 0.0f, 0.0f };
		float fov = track && track->Valid() ? track->fov : 70.0f;

		if (track && track->Valid()) {
			std::array<float, 3> pos{};
			std::array<float, 4> rot{};
			if (track->Sample(a_musicTime, pos, rot)) {
				// Authored relative to the dancer's capture rig root (Z-up, +Y forward).
				const RE::NiPoint3 rel{ pos[0], pos[1], pos[2] + track->heightOffset };
				worldPos = anchorPos + RotateZ(rel, anchorYaw + track->yawDegrees * kDegToRad);
				forward = RotateZ(QuatRotate(rot, { 0.0f, 1.0f, 0.0f }),
					anchorYaw + track->yawDegrees * kDegToRad);
			}
		} else {
			// No preset camera track: smooth idle-camera orbit around the dancer,
			// replacing the vanilla inactivity selfie camera.
			if (!manual) {
				orbitAngle += orbitSpeed * kDegToRad * a_delta;
			}
			const float radius = 230.0f;
			worldPos = anchorPos + RE::NiPoint3{
				std::cos(orbitAngle) * radius, std::sin(orbitAngle) * radius, 135.0f };
			const auto base = center->GetPosition();
			const RE::NiPoint3 focus{ base.x, base.y, base.z + 105.0f };
			forward = focus - worldPos;
		}

		if (forward.Length() > 1e-4f) {
			forward = forward / forward.Length();
			lastForward = forward;
		}
		worldPos = worldPos + manualOffset;
		ApplyPose(center, worldPos, forward, fov);
	}

	void LDACameraController::Stop()
	{
		Restore();
		track = nullptr;
		dancer.reset();
		active = false;
		manual = false;
		returning = false;
		manualOffset = { 0.0f, 0.0f, 0.0f };
		idleTimer = 0.0f;
	}
}
