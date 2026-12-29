#pragma once

namespace VE
{
	namespace SMFMenu
	{
		// Registers the SMF 3.x settings page and the optional song-wheel HUD.
		// Safe to call when SMF is absent.
		bool Register();

		// Called from the game frame hook, outside ImGui rendering.
		// Auto-saves any settings changed in the menu (no manual Save button).
		void FlushIfDirty();

		void Unregister();
	}
}
