#include "PCH.h"

#include "SessionInputGate.h"
#include "Platform.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <vector>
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
	PlayerInputFn g_original{ nullptr };

	// Original inputEventHandlingEnabled states captured when ownership was
	// acquired, restored when ownership is released.
	struct SavedHandler
	{
		RE::PlayerInputHandler* ptr{ nullptr };
		bool                    wasEnabled{ false };
	};
	std::mutex                g_handlerLock;
	std::vector<SavedHandler> g_saved;

	void CollectHandlers(std::vector<RE::PlayerInputHandler*>& a_out)
	{
		a_out.clear();
		auto* pc = RE::PlayerControls::GetSingleton();
		if (!pc) return;
		auto add = [&](RE::PlayerInputHandler* h) {
			if (!h) return;
			if (std::find(a_out.begin(), a_out.end(), h) == a_out.end()) a_out.push_back(h);
		};
		for (auto* h : pc->handlers) add(h);
		add(reinterpret_cast<RE::PlayerInputHandler*>(pc->movementHandler));
		add(reinterpret_cast<RE::PlayerInputHandler*>(pc->attackBlockHandler));
		add(reinterpret_cast<RE::PlayerInputHandler*>(pc->lookHandler));
		add(reinterpret_cast<RE::PlayerInputHandler*>(pc->sprintHandler));
		add(reinterpret_cast<RE::PlayerInputHandler*>(pc->readyWeaponHandler));
		add(reinterpret_cast<RE::PlayerInputHandler*>(pc->activateHandler));
		add(reinterpret_cast<RE::PlayerInputHandler*>(pc->jumpHandler));
		add(reinterpret_cast<RE::PlayerInputHandler*>(pc->shoutHandler));
		add(reinterpret_cast<RE::PlayerInputHandler*>(pc->runHandler));
		add(reinterpret_cast<RE::PlayerInputHandler*>(pc->sneakHandler));
		add(reinterpret_cast<RE::PlayerInputHandler*>(pc->togglePOVHandler));
	}

	void DisableHandlers()
	{
		std::vector<RE::PlayerInputHandler*> handlers;
		CollectHandlers(handlers);
		int changed = 0;
		{
		std::scoped_lock lock(g_handlerLock);
		for (auto* h : handlers) {
			const bool enabled = h->IsInputEventHandlingEnabled();
			const bool known = std::any_of(g_saved.begin(), g_saved.end(),
				[h](const SavedHandler& s) { return s.ptr == h; });
			if (!known) {
				g_saved.push_back(SavedHandler{ h, enabled });
			}
			if (enabled) {
				h->SetInputEventHandlingEnabled(false);
				++changed;
			}
		}
		}
		spdlog::info("[VictoryEncore] input handlers disabled for showcase (handlers={} changed={})",
			handlers.size(), changed);
	}

	void RestoreHandlers()
	{
		std::vector<RE::PlayerInputHandler*> handlers;
		CollectHandlers(handlers);
		std::scoped_lock lock(g_handlerLock);
		for (auto* h : handlers) {
			for (const auto& s : g_saved) {
				if (s.ptr == h) {
					h->SetInputEventHandlingEnabled(s.wasEnabled);
					break;
				}
			}
		}
		g_saved.clear();
	}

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
		// Zero all player input vectors: the dancing actor is idle and no
		// input may reach vanilla combat/camera/movement handlers.
		if (a_pc) {
			a_pc->data.moveInputVec = { 0.0f, 0.0f };
			a_pc->data.lookInputVec = { 0.0f, 0.0f };
			a_pc->data.prevMoveVec = { 0.0f, 0.0f };
			a_pc->data.prevLookVec = { 0.0f, 0.0f };
			a_pc->data.autoMove = false;
		}
		// Stop every gameplay input event from propagating to downstream
		// sinks (vanilla attack/block, camera overhauls, dodge, etc.).
		// Only an already-open menu keeps its input.
		auto* ui = RE::UI::GetSingleton();
		const bool menuOpen = ui && ui->IsShowingMenus();
		return menuOpen ? RE::BSEventNotifyControl::kContinue
		                : RE::BSEventNotifyControl::kStop;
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
		const bool was = g_owned.exchange(a_owned, std::memory_order_acq_rel);
		if (a_owned && !was) {
			try {
				DisableHandlers();
			} catch (...) {
			}
		} else if (!a_owned && was) {
			try {
				RestoreHandlers();
			} catch (...) {
			}
		}
	}

	bool SessionInputGate::Owned() const noexcept
	{
		return g_owned.load(std::memory_order_acquire);
	}

	void SessionInputGate::Enforce() noexcept
	{
		if (!g_owned.load(std::memory_order_acquire)) return;
		std::vector<RE::PlayerInputHandler*> handlers;
		CollectHandlers(handlers);
		for (auto* h : handlers) {
			if (h->IsInputEventHandlingEnabled()) h->SetInputEventHandlingEnabled(false);
		}
	}
}
