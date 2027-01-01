#include "PCH.h"

#include "SessionInputGate.h"

#include "Platform.h"

#include <atomic>
#include <filesystem>
#include <windows.h>

namespace
{
	using namespace VE;

	// LDA:R: `InputFn originalPlayerInput` — slot 1 of the PlayerControls
	// primary vtable has this ABI (verified on SE 1.5.97 / AE 1.6.1170).
	using PlayerInputFn = RE::BSEventNotifyControl (*)(RE::PlayerControls*,
		const RE::InputEvent**, RE::BSTEventSource<RE::InputEvent*>*);

	constexpr std::size_t kSlot = 1;

	std::atomic<bool> g_installed{ false };
	std::atomic<bool> g_owned{ false };
	std::atomic<float> g_mouseDX{ 0.0f };
	std::atomic<float> g_mouseDY{ 0.0f };
	PlayerInputFn g_original{ nullptr };

	bool Executable(std::uintptr_t a_address) noexcept
	{
		MEMORY_BASIC_INFORMATION info{};
		return a_address && ::VirtualQuery(reinterpret_cast<const void*>(a_address), &info, sizeof(info)) &&
			info.State == MEM_COMMIT &&
			!(info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
			(info.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
	}

	RE::BSEventNotifyControl PlayerInputThunk(RE::PlayerControls* a_pc,
		const RE::InputEvent** a_events, RE::BSTEventSource<RE::InputEvent*>* a_source)
	{
		if (!g_owned.load(std::memory_order_acquire)) {
			return g_original ? g_original(a_pc, a_events, a_source)
							  : RE::BSEventNotifyControl::kContinue;
		}
		// LDA:R PlayerInput: zero the input vectors and swallow the pass.
		if (a_pc) {
			a_pc->data.moveInputVec = { 0.0f, 0.0f };
			a_pc->data.lookInputVec = { 0.0f, 0.0f };
			a_pc->data.prevMoveVec = { 0.0f, 0.0f };
			a_pc->data.prevLookVec = { 0.0f, 0.0f };
			a_pc->data.autoMove = false;
		}
		// Dancing counts as idle: all movement and look input stays zeroed.
		// Capture mouse-look deltas for the showcase free camera and stop
		// mouse clicks from reaching downstream sinks (vanilla attack /
		// camera-overhaul input handlers), so LMB/RMB cannot interrupt the
		// performance. Menus stay interactive, and keyboard input (SMF menu
		// toggle) is never stopped.
		auto* ui = RE::UI::GetSingleton();
		const bool menuOpen = ui && ui->IsShowingMenus();
		bool mouseButton = false;
		if (!menuOpen && a_events) {
			for (auto* event = *a_events; event; event = event->next) {
				if (event->GetEventType() == RE::INPUT_EVENT_TYPE::kButton &&
					event->GetDevice() == RE::INPUT_DEVICE::kMouse) {
					mouseButton = true;
				} else if (event->GetEventType() == RE::INPUT_EVENT_TYPE::kMouseMove) {
					const auto* move = static_cast<const RE::MouseMoveEvent*>(event);
					g_mouseDX.fetch_add(static_cast<float>(move->mouseInputX), std::memory_order_relaxed);
					g_mouseDY.fetch_add(static_cast<float>(move->mouseInputY), std::memory_order_relaxed);
				}
			}
		}
		return (!menuOpen && mouseButton)
			? RE::BSEventNotifyControl::kStop
			: RE::BSEventNotifyControl::kContinue;
	}
}

namespace VE
{
	SessionInputGate& SessionInputGate::Get()
	{
		static SessionInputGate instance;
		return instance;
	}

	bool SessionInputGate::Install()
	{
		if (g_installed.load(std::memory_order_acquire)) return true;

		auto* pc = RE::PlayerControls::GetSingleton();
		if (!pc) {
			spdlog::error("[VictoryEncore] PlayerControls unavailable; input gate not installed");
			return false;
		}
		// The singleton's first pointer is the primary vtable — no address
		// library ID needed, resolves on any runtime.
		auto** vtable = *reinterpret_cast<void***>(pc);
		if (!vtable) return false;

		void* original = vtable[kSlot];
		if (!Executable(reinterpret_cast<std::uintptr_t>(original))) {
			spdlog::error("[VictoryEncore] PlayerControls vtable slot {} is not executable", kSlot);
			return false;
		}
		{
			HMODULE mod{};
			wchar_t filename[MAX_PATH]{};
			if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
					GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
					reinterpret_cast<LPCWSTR>(original), &mod) &&
				::GetModuleFileNameW(mod, filename, MAX_PATH)) {
				spdlog::info("[VictoryEncore] input gate chain: previousModule={} address={:X}",
					std::filesystem::path(filename).filename().string(),
					reinterpret_cast<std::uintptr_t>(original));
			}
		}
		void* ignored = nullptr;
		if (!VE::Platform::PatchSlot(&vtable[kSlot], reinterpret_cast<void*>(&PlayerInputThunk), ignored)) {
			spdlog::error("[VictoryEncore] failed to hook PlayerControls input");
			return false;
		}
		g_original = reinterpret_cast<PlayerInputFn>(original);
		g_installed.store(true, std::memory_order_release);
		spdlog::info("[VictoryEncore] session input gate installed (PlayerControls slot {})", kSlot);
		return true;
	}

	void SessionInputGate::SetOwned(bool a_owned) noexcept
	{
		if (!a_owned) {
			g_mouseDX.store(0.0f, std::memory_order_relaxed);
			g_mouseDY.store(0.0f, std::memory_order_relaxed);
		}
		g_owned.store(a_owned, std::memory_order_release);
	}

	bool SessionInputGate::Owned() const noexcept
	{
		return g_owned.load(std::memory_order_acquire);
	}

	void SessionInputGate::TakeMouseDelta(float& a_dx, float& a_dy) noexcept
	{
		a_dx = g_mouseDX.exchange(0.0f, std::memory_order_acq_rel);
		a_dy = g_mouseDY.exchange(0.0f, std::memory_order_acq_rel);
	}
}
