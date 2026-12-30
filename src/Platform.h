#pragma once

namespace VE::Platform
{
	bool IsKeyDown(int a_vk);
	bool PatchSlot(void** a_slot, void* a_replacement, void*& a_original);
}
