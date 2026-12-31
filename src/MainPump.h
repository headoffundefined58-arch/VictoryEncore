#pragma once

namespace VE::MainPump
{
	// Monotonic counter bumped once per Main::Update invocation. Lets
	// Showcase::OnFrame coalesce the multiple per-frame drivers.
	std::uint64_t FrameSerial() noexcept;

	// Installs the per-frame main-thread pump by patching the E8 call inside
	// Main::Update (LDA:R-verified call site). Returns false on failure.
	bool Install();
}

