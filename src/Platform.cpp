#include "PCH.h"

#include "Platform.h"

#include <windows.h>

namespace VE::Platform
{
	bool IsKeyDown(int a_vk)
	{
		return (::GetAsyncKeyState(a_vk) & 0x8000) != 0;
	}

	bool PatchSlot(void** a_slot, void* a_replacement, void*& a_original)
	{
		if (!a_slot || !a_replacement) {
			return false;
		}
		void* current = *a_slot;
		if (!current || current == a_replacement) {
			return false;
		}
		DWORD oldProtect = 0;
		if (!::VirtualProtect(a_slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &oldProtect)) {
			spdlog::error("[VictoryEncore] VirtualProtect failed ({})", ::GetLastError());
			return false;
		}
		a_original = current;
		*a_slot = a_replacement;
		DWORD restored = 0;
		::VirtualProtect(a_slot, sizeof(void*), oldProtect, &restored);
		return true;
	}
}
