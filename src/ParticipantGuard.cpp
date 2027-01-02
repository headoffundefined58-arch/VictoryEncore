#include "PCH.h"

#include "ParticipantGuard.h"
#include "Platform.h"

#include <windows.h>

#include <atomic>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
	constexpr std::size_t kHealthDamageSlot = 0x104;
	constexpr std::size_t kKillImplSlot = 0x10E;

	using HealthDamageFn = void (*)(RE::Actor*, RE::Actor*, float);
	using KillImplFn = void (*)(RE::Actor*, RE::Actor*, float, bool, bool);

	struct TableHooks
	{
		HealthDamageFn healthDamage{ nullptr };
		KillImplFn     killImpl{ nullptr };
	};

	std::mutex                                  g_lock{};
	std::unordered_map<void*, TableHooks>       g_tables{};
	std::unordered_set<RE::Actor*>              g_protected{};
	std::atomic<bool>                           g_active{ false };

	// Permanent PlayerCharacter vtable hooks: the showcase protection and
	// the NPC-kill interception (player defeat -> victory showcase) both go
	// through them. Installed once at startup.
	VE::ParticipantGuard::PlayerKillInterceptFn g_playerKillIntercept{ nullptr };
	HealthDamageFn g_playerHealthDamage{ nullptr };
	KillImplFn     g_playerKillImpl{ nullptr };
	std::atomic<bool> g_playerHooks{ false };

	bool Executable(std::uintptr_t a_address) noexcept;

	bool PlayerBlockDamage(RE::Actor* a_this)
	{
		if (!g_active.load(std::memory_order_acquire)) return false;
		std::scoped_lock lock(g_lock);
		return g_protected.contains(a_this);
	}

	void PlayerHealthDamageThunk(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage)
	{
		if (PlayerBlockDamage(a_this)) return;
		if (g_playerHealthDamage) g_playerHealthDamage(a_this, a_attacker, a_damage);
	}

	void PlayerKillImplThunk(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage,
		bool a_sendEvent, bool a_ragdoll)
	{
		if (PlayerBlockDamage(a_this)) return;
		if (g_playerKillIntercept && g_playerKillIntercept(a_this, a_attacker)) return;
		if (g_playerKillImpl) g_playerKillImpl(a_this, a_attacker, a_damage, a_sendEvent, a_ragdoll);
	}

	bool InstallPlayerHooks()
	{
		if (g_playerHooks.load(std::memory_order_acquire)) return true;
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) return false;
		auto** vtable = *reinterpret_cast<void***>(player);
		if (!vtable) return false;
		void* originals[2] = { vtable[kHealthDamageSlot], vtable[kKillImplSlot] };
		for (const void* fn : originals) {
			if (!Executable(reinterpret_cast<std::uintptr_t>(fn))) {
				spdlog::error("[VictoryEncore] player vtable damage slots not executable");
				return false;
			}
		}
		void* ignored = nullptr;
		if (!VE::Platform::PatchSlot(&vtable[kHealthDamageSlot],
				reinterpret_cast<void*>(&PlayerHealthDamageThunk), ignored)) {
			return false;
		}
		if (!VE::Platform::PatchSlot(&vtable[kKillImplSlot],
				reinterpret_cast<void*>(&PlayerKillImplThunk), ignored)) {
			VE::Platform::PatchSlot(&vtable[kHealthDamageSlot], originals[0], ignored);
			return false;
		}
		g_playerHealthDamage = reinterpret_cast<HealthDamageFn>(originals[0]);
		g_playerKillImpl = reinterpret_cast<KillImplFn>(originals[1]);
		g_playerHooks.store(true, std::memory_order_release);
		return true;
	}

	bool Executable(std::uintptr_t a_address) noexcept
	{
		MEMORY_BASIC_INFORMATION info{};
		return a_address && ::VirtualQuery(reinterpret_cast<const void*>(a_address), &info, sizeof(info)) &&
			info.State == MEM_COMMIT &&
			!(info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
			(info.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
	}

	// Returns false when the actor is protected; otherwise loads the original
	// function pointer under the lock and releases it before calling into the
	// engine (the original may re-enter KillImpl on the same thread).
	bool ResolveHealthDamage(RE::Actor* a_actor, HealthDamageFn& a_fn)
	{
		std::scoped_lock lock(g_lock);
		if (g_active.load(std::memory_order_acquire) && g_protected.contains(a_actor)) return false;
		auto** vtable = a_actor ? *reinterpret_cast<void***>(a_actor) : nullptr;
		const auto it = vtable ? g_tables.find(vtable) : g_tables.end();
		a_fn = it == g_tables.end() ? nullptr : it->second.healthDamage;
		return true;
	}

	bool ResolveKillImpl(RE::Actor* a_actor, KillImplFn& a_fn)
	{
		std::scoped_lock lock(g_lock);
		if (g_active.load(std::memory_order_acquire) && g_protected.contains(a_actor)) return false;
		auto** vtable = a_actor ? *reinterpret_cast<void***>(a_actor) : nullptr;
		const auto it = vtable ? g_tables.find(vtable) : g_tables.end();
		a_fn = it == g_tables.end() ? nullptr : it->second.killImpl;
		return true;
	}

	void HealthDamageThunk(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage)
	{
		HealthDamageFn original{ nullptr };
		if (!ResolveHealthDamage(a_this, original)) return;
		if (original) original(a_this, a_attacker, a_damage);
	}

	void KillImplThunk(RE::Actor* a_this, RE::Actor* a_attacker, float a_damage,
		bool a_sendEvent, bool a_ragdollInstant)
	{
		KillImplFn original{ nullptr };
		if (!ResolveKillImpl(a_this, original)) return;
		if (original) original(a_this, a_attacker, a_damage, a_sendEvent, a_ragdollInstant);
	}

	// Locks physical/AI/scene state once (and refreshes it every frame).
	void LockActor(RE::Actor* a_actor)
	{
		if (!a_actor) return;
		if (a_actor->GetCurrentScene()) a_actor->SetCurrentScene(nullptr);
		if (a_actor->IsInCombat()) a_actor->StopCombat();
		if (a_actor->IsAIEnabled()) a_actor->EnableAI(false);
		a_actor->StopMoving(1.0f);
		a_actor->SetCollision(false);
		if (auto* cc = a_actor->GetCharController()) {
			cc->flags.set(RE::CHARACTER_FLAGS::kNoSim,
				RE::CHARACTER_FLAGS::kNoCharacterCollisions,
				RE::CHARACTER_FLAGS::kNotPushablePermanent);
			cc->gravity = 0.0f;
		}
	}
}

namespace VE
{
	ParticipantGuard& ParticipantGuard::Get()
	{
		static ParticipantGuard instance;
		return instance;
	}

	bool ParticipantGuard::Active() const noexcept
	{
		return g_active.load(std::memory_order_acquire);
	}

	bool ParticipantGuard::IsProtected(RE::Actor* a_actor) const noexcept
	{
		if (!g_active.load(std::memory_order_acquire) || !a_actor) return false;
		std::scoped_lock lock(g_lock);
		return g_protected.contains(a_actor);
	}

	void ParticipantGuard::Protect(const std::vector<RE::NiPointer<RE::Actor>>& a_actors)
	{
		Unprotect();
		std::size_t count = 0;
		{
			std::scoped_lock lock(g_lock);
			for (const auto& handle : a_actors) {
				auto* actor = handle.get();
				if (!actor) continue;
				auto** vtable = *reinterpret_cast<void***>(actor);
				if (!vtable) continue;
				if (!g_tables.contains(vtable)) {
					void* originals[2] = { vtable[kHealthDamageSlot], vtable[kKillImplSlot] };
					if (!Executable(reinterpret_cast<std::uintptr_t>(originals[0])) ||
						!Executable(reinterpret_cast<std::uintptr_t>(originals[1]))) {
						spdlog::error("[VictoryEncore] actor vtable damage slots not executable");
						continue;
					}
					void* ignored = nullptr;
					if (!Platform::PatchSlot(&vtable[kHealthDamageSlot],
							reinterpret_cast<void*>(&HealthDamageThunk), ignored)) {
						continue;
					}
					if (!Platform::PatchSlot(&vtable[kKillImplSlot],
							reinterpret_cast<void*>(&KillImplThunk), ignored)) {
						Platform::PatchSlot(&vtable[kHealthDamageSlot], originals[0], ignored);
						continue;
					}
					g_tables.emplace(vtable, TableHooks{
						reinterpret_cast<HealthDamageFn>(originals[0]),
						reinterpret_cast<KillImplFn>(originals[1]) });
				}
				g_protected.insert(actor);
			}
			count = g_protected.size();
			if (count > 0) g_active.store(true, std::memory_order_release);
		}
		if (count > 0) {
			std::vector<RE::Actor*> snapshot;
			{
				std::scoped_lock lock(g_lock);
				snapshot.assign(g_protected.begin(), g_protected.end());
			}
			for (auto* actor : snapshot) LockActor(actor);
			spdlog::info("[VictoryEncore] showcase guard: {} participants invulnerable "
			             "(damage/kill hooks, no knockback, no control effects)", count);
		}
	}

	void ParticipantGuard::Enforce()
	{
		if (!g_active.load(std::memory_order_acquire)) return;
		std::vector<RE::Actor*> snapshot;
		{
			std::scoped_lock lock(g_lock);
			snapshot.assign(g_protected.begin(), g_protected.end());
		}
		for (auto* actor : snapshot) {
			if (!actor) continue;
			LockActor(actor);
			auto* av = actor->AsActorValueOwner();
			if (!av) continue;
			const float baseHealth = av->GetBaseActorValue(RE::ActorValue::kHealth);
			// Undo scripted / residual damage and control effects.
			if (baseHealth > 0.0f && av->GetActorValue(RE::ActorValue::kHealth) < baseHealth) {
				av->SetActorValue(RE::ActorValue::kHealth, baseHealth);
			}
			for (const auto avEffect : { RE::ActorValue::kParalysis, RE::ActorValue::kGrabbed }) {
				if (av->GetActorValue(avEffect) > 0.01f) {
					av->RestoreActorValue(RE::ACTOR_VALUE_MODIFIER::kTemporary, avEffect, -100.0f);
					av->SetActorValue(avEffect, 0.0f);
				}
			}
			// Last-resort resurrection if an external script bypassed the hooks.
			const auto state = actor->AsActorState();
			if (actor->IsDead() || (state && state->GetLifeState() != RE::ACTOR_LIFE_STATE::kAlive)) {
				actor->SetLifeState(RE::ACTOR_LIFE_STATE::kAlive);
				if (baseHealth > 0.0f) av->SetActorValue(RE::ActorValue::kHealth, baseHealth);
				spdlog::warn("[VictoryEncore] showcase guard: restored '{}' to life", actor->GetName());
			}
		}
	}

	void ParticipantGuard::InstallPlayerKillIntercept(PlayerKillInterceptFn a_fn)
	{
		g_playerKillIntercept = a_fn;
		if (g_playerHooks.load(std::memory_order_acquire)) return;
		if (InstallPlayerHooks()) {
			spdlog::info("[VictoryEncore] player kill interception installed "
			             "(fatal NPC blows can start the NPC victory showcase)");
		}
	}

	void ParticipantGuard::Unprotect()
	{
		g_active.store(false, std::memory_order_release);
		std::scoped_lock lock(g_lock);
		for (auto& [table, hooks] : g_tables) {
			auto** vtable = static_cast<void**>(table);
			void* ignored = nullptr;
			if (hooks.healthDamage) {
				Platform::PatchSlot(&vtable[kHealthDamageSlot],
					reinterpret_cast<void*>(hooks.healthDamage), ignored);
			}
			if (hooks.killImpl) {
				Platform::PatchSlot(&vtable[kKillImplSlot],
					reinterpret_cast<void*>(hooks.killImpl), ignored);
			}
		}
		g_tables.clear();
		g_protected.clear();
	}
}
