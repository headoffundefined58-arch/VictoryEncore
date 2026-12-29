#pragma once

namespace VE
{
	namespace SMFMenu
	{
		// Registers the SMF 3.x settings page. Safe to call when SMF is absent.
		bool Register();

		// Called from the game frame hook, outside ImGui rendering.
		void FlushIfDirty();

		void Unregister();
	}
}
