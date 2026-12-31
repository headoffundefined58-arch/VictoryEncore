#include "PCH.h"

#include "Hooks.h"
#include "Platform.h"
#include "SMFMenu.h"
#include "Showcase.h"

namespace
{
	using namespace VE;

	constexpr std::size_t kActorUpdateSlot = 0x0AD;
	// TESCamera::Update is virtual slot 2 on PlayerCamera.
	constexpr std::size_t kCameraUpdateSlot = 2;

	using UpdateFn = void (*)(RE::Actor*, float);
	using CameraUpdateFn = void (*)(RE::PlayerCamera*);

	UpdateFn       g_originalActorUpdate{ nullptr };
	CameraUpdateFn g_originalCameraUpdate{ nullptr };

	void ActorUpdateThunk(RE::Actor* a_this, float a_delta)
	{
		if (g_originalActorUpdate) {
			g_originalActorUpdate(a_this, a_delta);
		}
		if (a_this && a_this == RE::PlayerCharacter::GetSingleton()) {
			SMFMenu::FlushIfDirty();
			Showcase::Get().OnFrame(a_delta);
		}
	}

	void CameraUpdateThunk(RE::PlayerCamera* a_this)
	{
		if (g_originalCameraUpdate) {
			g_originalCameraUpdate(a_this);
		}
		Showcase::Get().OnCameraUpdate(0.0f);
		// Fallback tick: if the player-actor update path stalls (e.g. its
		// Update call stops arriving), PlayerCamera::Update — which runs on
		// the main thread every frame in every camera mode — keeps the
		// showcase/preview clock, audio and animation advance alive.
		if (Showcase::Get().ShouldCameraDriveTick()) {
			Showcase::Get().OnFrame(0.016f);
		}
	}
}

namespace VE::Hooks
{
	bool Install()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* cam = RE::PlayerCamera::GetSingleton();
		if (!player || !cam) {
			spdlog::error("[VictoryEncore] player or camera unavailable, hooks not installed");
			return false;
		}

		auto** actorVT = *reinterpret_cast<void***>(player);
		auto** camVT = *reinterpret_cast<void***>(cam);
		if (!actorVT || !camVT) {
			spdlog::error("[VictoryEncore] vtable pointer null");
			return false;
		}

		if (!g_originalActorUpdate) {
			if (!Platform::PatchSlot(&actorVT[kActorUpdateSlot],
					reinterpret_cast<void*>(&ActorUpdateThunk),
					reinterpret_cast<void*&>(g_originalActorUpdate))) {
				spdlog::error("[VictoryEncore] failed to hook Actor::Update");
				return false;
			}
		}
		if (!g_originalCameraUpdate) {
			if (!Platform::PatchSlot(&camVT[kCameraUpdateSlot],
					reinterpret_cast<void*>(&CameraUpdateThunk),
					reinterpret_cast<void*&>(g_originalCameraUpdate))) {
				spdlog::error("[VictoryEncore] failed to hook PlayerCamera::Update");
				return false;
			}
		}
		spdlog::info("[VictoryEncore] hooks installed (Actor::Update + PlayerCamera::Update guard)");
		return true;
	}
}
