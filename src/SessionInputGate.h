#pragma once

namespace VE
{
	// LDA:R session input policy (replicated from Lets-Dance-Again-Reprise
	// runtime/plugin.cpp): while the showcase session owns input, the
	// PlayerControls input sink is short-circuited — the input vectors are
	// zeroed and every event is swallowed. This deliberately does NOT touch
	// ControlMap: mutating the control map inside the input-dispatch chain
	// crashes other input sinks (e.g. TK Dodge).
	//
	// Third-party sinks that bypass PlayerControls (TK Dodge registers its
	// own BSInputDeviceManager sink) still consult the PlayerInputHandler
	// flags: TK Dodge's canDodge() requires attackBlockHandler and
	// movementHandler to have inputEventHandlingEnabled == true. While a
	// show owns input we therefore disable every PlayerInputHandler on the
	// PlayerControls singleton, restore the original flags afterwards and
	// re-assert the disabled state every frame.
	class SessionInputGate
	{
	public:
		static SessionInputGate& Get();

		// Idempotent; hooks PlayerControls vtable slot 1.
		bool Install();

		void SetOwned(bool a_owned) noexcept;
		[[nodiscard]] bool Owned() const noexcept;

		// While owned: force every PlayerInputHandler disabled again.
		void Enforce() noexcept;
	};
}
