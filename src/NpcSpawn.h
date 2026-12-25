#pragma once
#include <cstdint>

namespace NpcSpawn
{
	bool Install(uintptr_t stateSlot);
	void ProcessQueue(uintptr_t motion);
	bool GuardVampMotion(uintptr_t motion, float deltaTime, void (__fastcall* update)(uintptr_t, float));
	void Cancel();
	void RefreshPreview();
	void DrawTab(float scale);
}
