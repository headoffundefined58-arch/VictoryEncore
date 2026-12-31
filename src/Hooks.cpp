#include "PCH.h"

#include "Hooks.h"
#include "Platform.h"
#include "SMFMenu.h"
#include "Showcase.h"

namespace
{
	using namespace VE;

	constexpr std::size_t kActorUpdateSlot = 0x0AD;

	using UpdateFn = void (*)(RE::Actor*, float);

	UpdateFn g_originalActorUpdate{ nullptr };

	void ActorUpdateThunk(RE::Actor* a_this, float a_delta)
	{
		if (g_originalActorUpdate) {
			g_originalActorUpdate(a_this, a_delta);
		}
		if (a_this && a_this == RE::PlayerCharacter::GetSingleton()) {
			SMFMenu::FlushIfDirty();
			// Secondary driver only: MainPump owns the per-frame tick.
			// Showcase::OnFrame coalesces duplicate drivers per frame.
			Showcase::Get().OnFrame(a_delta);
		}
	}
}

namespace VE::Hooks
{
	bool Install()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			spdlog::error("[VictoryEncore] player unavailable, hooks not installed");
			return false;
		}

		auto** actorVT = *reinterpret_cast<void***>(player);
		if (!actorVT) {
			spdlog::error("[VictoryEncore] actor vtable pointer null");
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
		spdlog::info("[VictoryEncore] hooks installed (Actor::Update; per-frame pump = MainPump)");
		return true;
	}
}
