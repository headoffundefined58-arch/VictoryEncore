#include "PCH.h"

#include "MainPump.h"
#include "Showcase.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <filesystem>

namespace
{
	using namespace VE;

	// The per-frame sub-call inside Main::Update that LDA:R (Dance Studio)
	// hijacks as its session pump. Both AE runtimes (1.6.640 / 1.6.1170) share
	// ID 36564 with call-site offset 0xC26; SE 1.5.97 is ID 35565 + 0x748.
#if defined(ENABLE_SKYRIM_AE)
	constexpr std::uint32_t kMainUpdateId  = 36564;
	constexpr std::size_t   kCallSiteDelta = 0xC26;
#else
	constexpr std::uint32_t kMainUpdateId  = 35565;
	constexpr std::size_t   kCallSiteDelta = 0x748;
#endif

	using UpdateFn = void (*)();

	UpdateFn            g_originalMainUpdate{ nullptr };
	std::atomic<bool>     g_pumpArmed{ false };
	std::atomic<std::uint64_t> g_frameSerial{ 0 };

	void MainUpdateThunk()
	{
		g_frameSerial.fetch_add(1, std::memory_order_acq_rel);
		if (g_originalMainUpdate) {
			g_originalMainUpdate();
		}
		// Runs on the main thread every frame in every state (gameplay, menus,
		// pause) - the showcase/preview clock, audio refill and camera pose all
		// hang off this. OnFrame coalesces duplicate drivers per frame.
		if (g_pumpArmed.load(std::memory_order_acquire)) {
			Showcase::Get().OnFrame(0.0f);
		}
	}

	bool ReadableRange(std::uintptr_t a_at, std::size_t a_size)
	{
		MEMORY_BASIC_INFORMATION info{};
		return a_at && a_size && a_at + a_size >= a_at &&
			::VirtualQuery(reinterpret_cast<void*>(a_at), &info, sizeof(info)) &&
			info.State == MEM_COMMIT &&
			!(info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
			a_at + a_size <= reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
	}

	bool PatchMemory(std::uintptr_t a_at, const void* a_bytes, std::size_t a_size)
	{
		DWORD protect{};
		if (!::VirtualProtect(reinterpret_cast<void*>(a_at), a_size, PAGE_EXECUTE_READWRITE, &protect)) {
			return false;
		}
		SIZE_T written{};
		const bool ok = ::WriteProcessMemory(::GetCurrentProcess(),
			reinterpret_cast<void*>(a_at), a_bytes, a_size, &written) && written == a_size;
		::FlushInstructionCache(::GetCurrentProcess(), reinterpret_cast<void*>(a_at), a_size);
		DWORD unused{};
		::VirtualProtect(reinterpret_cast<void*>(a_at), a_size, protect, &unused);
		return ok;
	}

	// LDA:R CallPatch, single site: redirect the 5-byte E8 call to our thunk
	// through a trampoline stub that preserves the original callee.
	struct CallPatch
	{
		std::uintptr_t             site{};
		std::uintptr_t             old{};
		std::array<unsigned char, 5> before{};
		std::array<unsigned char, 5> after{};

		bool Read()
		{
			if (!ReadableRange(site, 5)) return false;
			std::memcpy(before.data(), reinterpret_cast<void*>(site), 5);
			if (before[0] != 0xE8) return false;
			std::int32_t displacement{};
			std::memcpy(&displacement, before.data() + 1, 4);
			old = site + 5 + static_cast<std::uintptr_t>(displacement);
			return true;
		}

		bool Prepare(std::uintptr_t a_stub, std::uintptr_t a_hook)
		{
			const auto difference = static_cast<std::int64_t>(a_stub) - static_cast<std::int64_t>(site + 5);
			if (difference < INT32_MIN || difference > INT32_MAX) return false;
			unsigned char code[14] = { 0xFF, 0x25, 0, 0, 0, 0 };
			std::memcpy(code + 6, &a_hook, 8);
			std::memcpy(reinterpret_cast<void*>(a_stub), code, 14);
			::FlushInstructionCache(::GetCurrentProcess(), reinterpret_cast<void*>(a_stub), 14);
			after[0] = 0xE8;
			const std::int32_t relative = static_cast<std::int32_t>(difference);
			std::memcpy(after.data() + 1, &relative, 4);
			return true;
		}

		bool Unchanged() const
		{
			return ReadableRange(site, 5) &&
				std::memcmp(reinterpret_cast<void*>(site), before.data(), 5) == 0;
		}

		bool Commit()
		{
			return PatchMemory(site, after.data(), 5);
		}

		void Rollback()
		{
			PatchMemory(site, before.data(), 5);
		}
	};
}

namespace VE::MainPump
{
	std::uint64_t FrameSerial() noexcept
	{
		return g_frameSerial.load(std::memory_order_acquire);
	}

	bool Install()
	{
		if (g_originalMainUpdate) return true;

		const REL::Relocation<std::uintptr_t> mainUpdate{ REL::ID(kMainUpdateId) };
		CallPatch patch{ mainUpdate.address() + kCallSiteDelta };

		if (!patch.Read()) {
			spdlog::error("[VictoryEncore] Main::Update call-site preflight failed (id={} +{:#x}, not E8)",
				kMainUpdateId, kCallSiteDelta);
			return false;
		}
		HMODULE owner{};
		wchar_t filename[MAX_PATH]{};
		if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
				GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				reinterpret_cast<LPCWSTR>(patch.old), &owner) &&
			::GetModuleFileNameW(owner, filename, MAX_PATH)) {
			spdlog::info("[VictoryEncore] Main::Update pump target: {} @ {:X}",
				std::filesystem::path(filename).filename().string(), patch.old);
		}

		SKSE::AllocTrampoline(32);
		const auto stub = reinterpret_cast<std::uintptr_t>(SKSE::GetTrampoline().allocate(32));
		if (!stub || !patch.Prepare(stub, reinterpret_cast<std::uintptr_t>(&MainUpdateThunk))) {
			spdlog::error("[VictoryEncore] Main::Update pump trampoline allocation failed");
			return false;
		}
		if (!patch.Unchanged() || !patch.Commit()) {
			patch.Rollback();
			spdlog::error("[VictoryEncore] Main::Update pump patch rejected (site changed)");
			return false;
		}
		g_originalMainUpdate = reinterpret_cast<UpdateFn>(patch.old);
		std::atomic_thread_fence(std::memory_order_release);
		g_pumpArmed.store(true, std::memory_order_release);
		spdlog::info("[VictoryEncore] main update pump installed (Main::Update +{:#x})",
			kCallSiteDelta);
		return true;
	}
}
