#pragma once

namespace VE
{
	// LDA:R session input policy (replicated from Lets-Dance-Again-Reprise
	// runtime/plugin.cpp): while the showcase session owns input, the
	// PlayerControls input sink is short-circuited — the input vectors are
	// zeroed and every event is swallowed. This deliberately does NOT touch
	// ControlMap: mutating the control map inside the input-dispatch chain
	// crashes other input sinks (e.g. TK Dodge).
	class SessionInputGate
	{
	public:
		static SessionInputGate& Get();

		// Idempotent; hooks PlayerControls vtable slot 1.
		bool Install();

		void SetOwned(bool a_owned) noexcept;
		[[nodiscard]] bool Owned() const noexcept;

		// Mouse-look deltas accumulated from the swallowed InputEvent stream
		// (MouseMoveEvent) while the gate owns input; the free camera is the
		// only consumer. Returns and clears the pending counts.
		void TakeMouseDelta(float& a_dx, float& a_dy) noexcept;
	};
}
