#include "PCH.h"

#include "LDAAnimationClock.h"
#include "Platform.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
	using namespace VE;

	// Address Library IDs for hkbClipGenerator's vftable (LDA:R verified across
	// SE 1.5.97 / AE 1.6.640 / AE 1.6.1170).
	constexpr REL::VariantID kClipVTable{ 278766, 226785, 0x17a5bd8 };
	constexpr std::size_t kUpdateSlot = 5;
	constexpr std::size_t kDeactivateSlot = 7;
	constexpr std::size_t kGenerateSlot = 0x17;

	// CommonLibSSE-NG v3.6.0's hkbClipGenerator predates cropStartAmountLocalTime.
	// Use the verified runtime offsets from LDA:R's vendored CommonLib instead.
	constexpr std::size_t kOffPlaybackSpeed = 0x064;
	constexpr std::size_t kOffUserControlledFraction = 0x06C;
	constexpr std::size_t kOffMode = 0x072;
	constexpr std::size_t kOffAnimationControl = 0x088;
	constexpr std::size_t kOffLocalTime = 0x0F0;
	constexpr std::size_t kOffTime = 0x0F4;
	constexpr std::size_t kCtrlOffLocalTime = 0x010;
	constexpr std::size_t kCtrlOffBinding = 0x038;
	constexpr std::size_t kBindOffAnimation = 0x018;
	constexpr std::size_t kAnimOffDuration = 0x014;
	constexpr std::uint8_t kModeUserControlled = 2;

	using ClipUpdateFn = void (*)(RE::hkbClipGenerator*, const RE::hkbContext&, float);
	using ClipDeactivateFn = void (*)(RE::hkbClipGenerator*, const RE::hkbContext&);
	using ClipGenerateFn = void (*)(RE::hkbClipGenerator*, const RE::hkbContext&, const void**, void*, float);

	float ReadF32(const void* a_ptr, std::size_t a_off) noexcept
	{
		float v = 0.0f;
		std::memcpy(&v, static_cast<const std::byte*>(a_ptr) + a_off, sizeof(v));
		return v;
	}

	void WriteF32(void* a_ptr, std::size_t a_off, float a_value) noexcept
	{
		std::memcpy(static_cast<std::byte*>(a_ptr) + a_off, &a_value, sizeof(a_value));
	}

	void* ReadPtr(const void* a_ptr, std::size_t a_off) noexcept
	{
		void* v = nullptr;
		std::memcpy(&v, static_cast<const std::byte*>(a_ptr) + a_off, sizeof(v));
		return v;
	}

	void WriteU8(void* a_ptr, std::size_t a_off, std::uint8_t a_value) noexcept
	{
		std::memcpy(static_cast<std::byte*>(a_ptr) + a_off, &a_value, sizeof(a_value));
	}

	struct SavedClip
	{
		std::uint64_t epoch{ 0 };
		const void* character{ nullptr };
		float playbackSpeed{ 0.0f };
		float fraction{ 0.0f };
		float localTime{ 0.0f };
		float time{ 0.0f };
		float controlLocalTime{ 0.0f };
		std::uint8_t mode{ 0 };
		void* control{ nullptr };
	};

	struct Playback
	{
		std::uint64_t epoch{ 0 };
		std::unordered_set<const void*> characters{};
		std::string submod{};
		double duration{ 0.0 };
		double seconds{ 0.0 };
	};

	std::atomic<OAR_API::Animations::IAnimationsInterface*> g_oar{ nullptr };
	std::atomic<std::uint64_t> g_epoch{ 0 };
	std::atomic<bool> g_active{ false };
	std::atomic<std::uint32_t> g_clocked{ 0 };
	std::mutex g_lock{};
	Playback g_playback{};
	std::unordered_map<RE::hkbClipGenerator*, SavedClip> g_clips{};
	std::unordered_map<const void*, std::uint32_t> g_clipCounts{};

	void ReleaseClip(const RE::hkbClipGenerator* a_clip, const SavedClip& a_saved) noexcept
	{
		if (a_saved.character) {
			if (auto it = g_clipCounts.find(a_saved.character); it != g_clipCounts.end()) {
				if (it->second <= 1) g_clipCounts.erase(it);
				else --it->second;
			}
		}
		(void)a_clip;
	}

	ClipUpdateFn g_originalUpdate{ nullptr };
	ClipDeactivateFn g_originalDeactivate{ nullptr };
	ClipGenerateFn g_originalGenerate{ nullptr };

	bool IsDanceMod(const char* a_name) noexcept
	{
		if (!a_name) return false;
		const std::string_view name(a_name);
		return name == "LDA:R" || name == "Let's Dance Again: Reprise" || name == "Dance Studio";
	}

	void RestoreClip(RE::hkbClipGenerator* a_clip, const SavedClip& a_saved) noexcept
	{
		if (a_saved.control && ReadPtr(a_clip, kOffAnimationControl) != a_saved.control) return;
		WriteF32(a_clip, kOffPlaybackSpeed, a_saved.playbackSpeed);
		WriteF32(a_clip, kOffUserControlledFraction, a_saved.fraction);
		WriteF32(a_clip, kOffLocalTime, a_saved.localTime);
		WriteF32(a_clip, kOffTime, a_saved.time);
		WriteU8(a_clip, kOffMode, a_saved.mode);
		if (a_saved.control) {
			WriteF32(a_saved.control, kCtrlOffLocalTime, a_saved.controlLocalTime);
		}
	}

	Playback Snapshot() noexcept
	{
		std::scoped_lock lock(g_lock);
		return g_playback;
	}

	bool ClockClip(RE::hkbClipGenerator* a_clip, const RE::hkbContext& a_context)
	{
		auto* oar = g_oar.load(std::memory_order_acquire);
		if (!g_active.load(std::memory_order_acquire) || !oar || !a_clip) return false;
		const auto p = Snapshot();
		if (p.epoch == 0 || p.epoch != g_epoch.load(std::memory_order_acquire)) return false;
		// The OAR submod name (DS_<token>) is unique to the active dance and
		// only evaluates true while DanceTrigger holds our token, so matching
		// the submod is sufficient to identify our dance clips. The previous
		// character-instance whitelist silently dropped dancers whose graph
		// instance pointer differed from the one cached at show start.
		const auto info = oar->GetCurrentReplacementAnimationInfo(a_clip);
		if (!IsDanceMod(info.modName.c_str()) ||
			std::string_view(info.subModName.c_str()) != std::string_view(p.submod)) return false;

		const void* control = ReadPtr(a_clip, kOffAnimationControl);
		const void* binding = control ? ReadPtr(control, kCtrlOffBinding) : nullptr;
		const void* animation = binding ? ReadPtr(binding, kBindOffAnimation) : nullptr;
		const float duration = animation ? ReadF32(animation, kAnimOffDuration) : 0.0f;
		if (!animation || !std::isfinite(duration) || duration <= 0.0f ||
			std::abs(duration - static_cast<float>(p.duration)) > 0.005f) {
			return false;
		}

		std::scoped_lock lock(g_lock);
		if (p.epoch != g_epoch.load(std::memory_order_acquire)) return false;
		auto it = g_clips.find(a_clip);
		if (it == g_clips.end()) {
			if (g_clips.size() >= 256) return false;
			auto mode = std::uint8_t{};
			std::memcpy(&mode, static_cast<const std::byte*>(static_cast<const void*>(a_clip)) + kOffMode, 1);
			SavedClip saved;
			saved.epoch = p.epoch;
			saved.character = a_context.character;
			saved.playbackSpeed = ReadF32(a_clip, kOffPlaybackSpeed);
			saved.fraction = ReadF32(a_clip, kOffUserControlledFraction);
			saved.localTime = ReadF32(a_clip, kOffLocalTime);
			saved.time = ReadF32(a_clip, kOffTime);
			saved.mode = mode;
			saved.control = const_cast<void*>(control);
			saved.controlLocalTime = control ? ReadF32(control, kCtrlOffLocalTime) : 0.0f;
			it = g_clips.emplace(a_clip, saved).first;
			if (a_context.character) ++g_clipCounts[a_context.character];
			g_clocked.fetch_add(1, std::memory_order_acq_rel);
			spdlog::info("[VictoryEncore] OAR dance clip clocked: submod={} duration={:.3f}s",
				p.submod, duration);
		} else if (it->second.epoch != p.epoch || it->second.control != control) {
			RestoreClip(a_clip, it->second);
			ReleaseClip(a_clip, it->second);
			g_clips.erase(it);
			return false;
		}

		// Late character attribution: the first sighting can happen inside a
		// Generate context whose `character` is null. Adopt the real
		// character instance as soon as an Update carries it, otherwise
		// per-dancer tracking (did EVERY dancer actually get the dance clip?)
		// can never see that actor.
		if (it->second.character == nullptr && a_context.character != nullptr) {
			it->second.character = a_context.character;
			++g_clipCounts[a_context.character];
		}

		const float time = static_cast<float>((std::clamp)(p.seconds, 0.0, (std::max)(0.0, p.duration - 0.00001)));
		WriteU8(a_clip, kOffMode, kModeUserControlled);
		WriteF32(a_clip, kOffPlaybackSpeed, 0.0f);
		WriteF32(a_clip, kOffUserControlledFraction, time / duration);
		WriteF32(a_clip, kOffLocalTime, time);
		WriteF32(a_clip, kOffTime, time);
		if (control) {
			WriteF32(const_cast<void*>(control), kCtrlOffLocalTime, time);
		}
		return true;
	}

	void UpdateThunk(RE::hkbClipGenerator* a_clip, const RE::hkbContext& a_context, float a_dt)
	{
		if (!g_originalUpdate) return;
		try { ClockClip(a_clip, a_context); } catch (...) {}
		g_originalUpdate(a_clip, a_context, a_dt);
		try { ClockClip(a_clip, a_context); } catch (...) {}
	}

	void DeactivateThunk(RE::hkbClipGenerator* a_clip, const RE::hkbContext& a_context)
	{
		if (!g_originalDeactivate) return;
		try {
			std::scoped_lock lock(g_lock);
			if (auto it = g_clips.find(a_clip); it != g_clips.end()) {
				RestoreClip(a_clip, it->second);
				ReleaseClip(a_clip, it->second);
				g_clips.erase(it);
			}
		} catch (...) {}
		g_originalDeactivate(a_clip, a_context);
	}

	void GenerateThunk(RE::hkbClipGenerator* a_clip, const RE::hkbContext& a_context,
		const void** a_children, void* a_output, float a_offset)
	{
		if (!g_originalGenerate) return;
		try { ClockClip(a_clip, a_context); } catch (...) {}
		g_originalGenerate(a_clip, a_context, a_children, a_output, a_offset);
	}
}

namespace VE
{
	LDAAnimationClock& LDAAnimationClock::Get()
	{
		static LDAAnimationClock instance;
		return instance;
	}

	void LDAAnimationClock::SetOAR(OAR_API::Animations::IAnimationsInterface* a_oar) noexcept
	{
		g_oar.store(a_oar, std::memory_order_release);
	}

	bool ResolveOAR() noexcept
	{
		if (g_oar.load(std::memory_order_acquire)) return true;
		HMODULE mod = ::GetModuleHandleW(L"OpenAnimationReplacer.dll");
		if (!mod) return false;
		const auto request = reinterpret_cast<OAR_API::Animations::_RequestPluginAPI_Animations>(
			::GetProcAddress(mod, "RequestPluginAPI_Animations"));
		if (!request) return false;
		auto* api = request(OAR_API::Animations::InterfaceVersion::V1,
			"VictoryEncore", REL::Version{ 1, 0, 0, 0 });
		if (!api) return false;
		g_oar.store(api, std::memory_order_release);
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

	void LogHookOwner(const char* a_name, std::uintptr_t a_address) noexcept
	{
		HMODULE mod{};
		wchar_t filename[MAX_PATH]{};
		if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
			GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			reinterpret_cast<LPCWSTR>(a_address), &mod) &&
			::GetModuleFileNameW(mod, filename, MAX_PATH)) {
			spdlog::info("[VictoryEncore] OAR dance clock chain {}: {} @ {:X}",
				a_name, std::filesystem::path(filename).filename().string(), a_address);
		}
	}

	bool LDAAnimationClock::Install()
	{
		if (g_originalUpdate && g_originalDeactivate && g_originalGenerate) return true;
		if (!ResolveOAR()) {
			spdlog::warn("[VictoryEncore] OAR Animations API unavailable; dance clock not installed");
			return false;
		}
		REL::Relocation<std::uintptr_t> table{ kClipVTable };
		auto** vtable = reinterpret_cast<void**>(table.address());
		if (!vtable) return false;

		void** slots[] = {
			&vtable[kUpdateSlot], &vtable[kDeactivateSlot], &vtable[kGenerateSlot]
		};
		void* thunks[] = {
			reinterpret_cast<void*>(&UpdateThunk),
			reinterpret_cast<void*>(&DeactivateThunk),
			reinterpret_cast<void*>(&GenerateThunk)
		};
		const char* names[] = { "Update", "Deactivate", "Generate" };
		void* originals[3]{};
		for (std::size_t i = 0; i < 3; ++i) {
			// Only the slot CONTENT (the function pointer) must be executable;
			// the vtable itself lives in read-only data, so checking the slot
			// address would always fail and silently disable the clock.
			if (!Executable(reinterpret_cast<std::uintptr_t>(*slots[i]))) {
				spdlog::error("[VictoryEncore] hkbClipGenerator vtable {} is not executable", names[i]);
				return false;
			}
			originals[i] = *slots[i];
			LogHookOwner(names[i], reinterpret_cast<std::uintptr_t>(originals[i]));
		}

		std::size_t patched = 0;
		for (; patched < 3; ++patched) {
			void* ignored = nullptr;
			if (!Platform::PatchSlot(slots[patched], thunks[patched], ignored)) {
				break;
			}
		}
		if (patched != 3) {
			for (std::size_t i = 0; i < patched; ++i) {
				void* ignored = nullptr;
				Platform::PatchSlot(slots[i], originals[i], ignored);
			}
			spdlog::error("[VictoryEncore] failed to hook hkbClipGenerator vtable; rolled back {} slots", patched);
			return false;
		}
		g_originalUpdate = reinterpret_cast<ClipUpdateFn>(originals[0]);
		g_originalDeactivate = reinterpret_cast<ClipDeactivateFn>(originals[1]);
		g_originalGenerate = reinterpret_cast<ClipGenerateFn>(originals[2]);
		spdlog::info("[VictoryEncore] OAR dance clock installed (hkbClipGenerator Update/Deactivate/Generate)");
		return true;
	}

	void LDAAnimationClock::Start(std::uint64_t a_epoch, std::vector<const void*> a_characters,
		std::string a_submod, double a_duration)
	{
		Install();
		Stop();
		{
			std::scoped_lock lock(g_lock);
			g_playback.epoch = a_epoch;
			g_playback.characters = std::unordered_set<const void*>(a_characters.begin(), a_characters.end());
			g_playback.submod = std::move(a_submod);
			g_playback.duration = a_duration;
			g_playback.seconds = 0.0;
		}
		g_epoch.store(a_epoch, std::memory_order_release);
		g_active.store(true, std::memory_order_release);
		g_clocked.store(0, std::memory_order_release);
	}

	void LDAAnimationClock::SetSeconds(double a_seconds)
	{
		std::scoped_lock lock(g_lock);
		g_playback.seconds = a_seconds;
	}

	void LDAAnimationClock::Stop()
	{
		g_active.store(false, std::memory_order_release);
		const auto epoch = g_epoch.fetch_add(1, std::memory_order_acq_rel) + 1;
		std::scoped_lock lock(g_lock);
		for (auto& [clip, saved] : g_clips) {
			if (saved.epoch != epoch) {
				try { RestoreClip(clip, saved); } catch (...) {}
			}
		}
		g_clips.clear();
		g_clipCounts.clear();
		g_playback = Playback{};
	}

	bool LDAAnimationClock::Active() const noexcept
	{
		return g_active.load(std::memory_order_acquire);
	}

	std::uint32_t LDAAnimationClock::ClockedCount() const noexcept
	{
		return g_clocked.load(std::memory_order_acquire);
	}

	std::unordered_set<const void*> LDAAnimationClock::ClockedCharacters() const
	{
		std::scoped_lock lock(g_lock);
		std::unordered_set<const void*> out;
		out.reserve(g_clipCounts.size());
		for (const auto& [character, count] : g_clipCounts) {
			if (count > 0) out.insert(character);
		}
		return out;
	}

	OAR_API::Animations::IAnimationsInterface* LDAAnimationClock::OARApi()
	{
		ResolveOAR();
		return g_oar.load(std::memory_order_acquire);
	}
}
