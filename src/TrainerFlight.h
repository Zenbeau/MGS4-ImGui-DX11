#pragma once
#include <Windows.h>
#include <cstdint>
#include <atomic>

extern bool playerFly_Flag;
namespace TrainerFlight
{
    enum class Guard : unsigned { Active, Disabled, Initializing, TrainerMenu, Unfocused, GamePaused, Cutscene, NoPlayer, NoGameplayTime, InvalidState };
    extern std::atomic<unsigned> guardReason;
    extern std::atomic<unsigned long long> appliedSteps;
    bool Install(void* motionFunction, const volatile uint32_t* pauseFlags,
        void* cinematicCheck, const volatile float* clockState, uintptr_t registry, uintptr_t resolver);
    void Publish(bool ready, bool menuOpen, HWND window, bool speed, bool fly, float modifier);
    void Stop();
    void WaitForCalls();
    const char* Status();
}
