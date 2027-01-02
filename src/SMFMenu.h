#pragma once

namespace VE
{
	namespace SMFMenu
	{
		// Registers the SMF 3.x settings page.
		// Safe to call when SMF is absent.
		bool Register();

		// Called from the game frame hook, outside ImGui rendering.
		// Auto-saves any settings changed in the menu (no manual Save button).
		void FlushIfDirty();

		void Unregister();

		// Center-screen volume readout driven by numpad +/- during a dance.
		void ShowVolumeToast(int a_percent);

		// Top-left now-playing title during a dance showcase or preview.
		// nullptr clears the readout.
		void SetNowPlaying(const char* a_title);

		// Called from the ImGui render callback when a dance is selected.
		// Defers closing the SMF main menu to the engine update thread.
		void RequestCloseMainMenu() noexcept;

		// Called from the engine update thread, outside ImGui rendering.
		// Closes the SMF main menu once if a dance was just selected.
		// Returns true when it closed the menu on this call.
		[[nodiscard]] bool CloseMainMenuIfRequested();

		// True while the SMF main menu is open (ImGui overlay, not a
		// Scaleform UI menu). Used to defer preview mutations until the
		// menu is gone.
		[[nodiscard]] bool IsMainMenuOpen() noexcept;
	}
}
