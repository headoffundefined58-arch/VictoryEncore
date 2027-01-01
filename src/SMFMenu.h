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
	}
}
