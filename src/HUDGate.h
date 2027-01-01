#pragma once

#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

namespace VE
{
	// Draw-filter for the HUD Scaleform movies. Never writes movie
	// visibility, alpha, menu flags or HUD settings — a mod may change its
	// own HUD state while hidden and it resumes in that state.
	class HUDGate
	{
	public:
		static HUDGate& Get();

		bool Register();
		void Configure(bool a_hideMenus, bool a_hideNotifications);
		// Hides every Scaleform HUD movie during the dance (allHidden).
		void SetAllHidden(bool a_hidden) noexcept;
		void Restore() noexcept;

	private:
		using DisplayFn = void (*)(RE::GFxMovieView*);
		struct Hook
		{
			std::atomic<std::uintptr_t> table{};
			std::atomic<DisplayFn> original{};
		};

		std::array<Hook, 8> hooks{};
		std::mutex installLock{};
		std::vector<std::string> movies{};
		std::atomic<bool> hidden{ false };
		std::atomic<bool> allHidden{ false };

		HUDGate() = default;
		HUDGate(const HUDGate&) = delete;
		HUDGate& operator=(const HUDGate&) = delete;

		static void Display(RE::GFxMovieView* a_movie);
		static bool Loaded(RE::GFxMovieView* a_movie, RE::GFxValue* a_root) noexcept;
		void Install(RE::GFxMovieView* a_movie);
		[[nodiscard]] bool Matches(const char* a_url) const noexcept;
	};
}
