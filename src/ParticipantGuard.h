#pragma once

#include <vector>

namespace RE { class Actor; }

namespace VE
{
	// Makes every performer of a victory showcase invulnerable and immune to
	// stagger, knockback, grabs, paralysis and AI/scene state changes until
	// the performance ends.
	//
	// Hooks Actor::HandleHealthDamage (vtable 0x104) and Actor::KillImpl
	// (0x10E) on each unique actor vtable used by the cast, and re-enforces
	// the physical/AI/actor-value locks every frame.
	class ParticipantGuard
	{
	public:
		// Return true to block the player's death (e.g. the NPC-victory
		// showcase takes over instead of the reload screen).
		using PlayerKillInterceptFn = bool (*)(RE::Actor* a_player, RE::Actor* a_attacker);

		static ParticipantGuard& Get();

		void Protect(const std::vector<RE::NiPointer<RE::Actor>>& a_actors);
		void Unprotect();
		void Enforce();
		// Installs permanent damage/kill hooks on the PlayerCharacter vtable
		// and routes fatal blows through a_fn. Safe to call once at startup.
		void InstallPlayerKillIntercept(PlayerKillInterceptFn a_fn);

		[[nodiscard]] bool IsProtected(RE::Actor* a_actor) const noexcept;
		[[nodiscard]] bool Active() const noexcept;

	private:
		ParticipantGuard() = default;
		ParticipantGuard(const ParticipantGuard&) = delete;
		ParticipantGuard& operator=(const ParticipantGuard&) = delete;
	};
}
