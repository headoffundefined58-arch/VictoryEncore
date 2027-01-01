#include "PCH.h"

#include "HUDGate.h"

#include <algorithm>
#include <cctype>
#include <string_view>

namespace
{
	std::string FileName(std::string_view a_url)
	{
		const auto i = a_url.find_last_of("/\\");
		std::string name(a_url.substr(i == std::string_view::npos ? 0 : i + 1));
		std::transform(name.begin(), name.end(), name.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return name;
	}
}

namespace VE
{
	HUDGate& HUDGate::Get()
	{
		static HUDGate instance;
		return instance;
	}

	bool HUDGate::Register()
	{
		auto* api = SKSE::GetScaleformInterface();
		if (!api) return false;
		return api->Register(&Loaded, "VictoryEncoreHUD");
	}

	void HUDGate::Configure(bool a_hideMenus, bool a_hideNotifications)
	{
		if (!a_hideMenus && !a_hideNotifications) {
			Restore();
			return;
		}
		movies.clear();
		if (a_hideNotifications) movies.emplace_back("hudmenu.swf");
		if (a_hideMenus) {
			for (const char* name : { "hudmenu.swf", "truehud.swf", "widgetmenu.swf", "durabilitymenu.swf" }) {
				if (std::find(movies.begin(), movies.end(), name) == movies.end()) {
					movies.emplace_back(name);
				}
			}
		}
		hidden.store(true, std::memory_order_release);
	}

	void HUDGate::SetAllHidden(bool a_hidden) noexcept
	{
		allHidden.store(a_hidden, std::memory_order_release);
	}

	void HUDGate::Restore() noexcept
	{
		hidden.store(false, std::memory_order_release);
		allHidden.store(false, std::memory_order_release);
	}

	bool HUDGate::Matches(const char* a_url) const noexcept
	{
		if (!a_url) return false;
		const std::string name = FileName(a_url);
		for (const auto& candidate : movies) {
			if (candidate == name) return true;
		}
		return false;
	}

	void HUDGate::Display(RE::GFxMovieView* a_movie)
	{
		auto* self = &Get();
		if (!self || !a_movie) return;
		const auto table = *reinterpret_cast<std::uintptr_t*>(a_movie);
		DisplayFn original{};
		for (auto& h : self->hooks) {
			if (h.table.load(std::memory_order_acquire) == table) {
				original = h.original.load(std::memory_order_acquire);
				break;
			}
		}
		if (!original) return;
		if (self->allHidden.load(std::memory_order_acquire)) {
			// Hide every HUD movie while dancing; any actually open menu is
			// still allowed to render so the player is never stuck.
			auto* ui = RE::UI::GetSingleton();
			if (!ui || !ui->IsShowingMenus()) return;
		}
		if (self->hidden.load(std::memory_order_acquire)) {
			auto* def = a_movie->GetMovieDef();
			const char* url = def ? def->GetFileURL() : nullptr;
			if (self->Matches(url)) return;
		}
		original(a_movie);
	}

	bool HUDGate::Loaded(RE::GFxMovieView* a_movie, RE::GFxValue*) noexcept
	{
		try {
			if (a_movie) Get().Install(a_movie);
		} catch (...) {
		}
		return true;
	}

	void HUDGate::Install(RE::GFxMovieView* a_movie)
	{
		std::scoped_lock guard(installLock);
		const auto table = *reinterpret_cast<std::uintptr_t*>(a_movie);
		for (auto& h : hooks) {
			if (h.table.load(std::memory_order_acquire) == table) return;
		}
		for (auto& h : hooks) {
			if (h.table.load(std::memory_order_acquire) != 0) continue;
			auto** vtable = *reinterpret_cast<void***>(a_movie);
			const auto original = reinterpret_cast<DisplayFn>(vtable[0x26]);
			if (original == &Display) return;
			h.original.store(original, std::memory_order_release);
			h.table.store(table, std::memory_order_release);
			REL::Relocation<std::uintptr_t>(table).write_vfunc(0x26, &Display);
			return;
		}
		spdlog::warn("[VictoryEncore] HUD render filter: movie implementation limit reached");
	}
}
