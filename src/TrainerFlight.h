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
    // The native hit list is scratch storage. Only query on the motion thread.
    struct Contact { float height, normalY; };
    enum class SweepResult { Invalid, Clear, Blocked };
    SweepResult SweepSphere(uintptr_t motion, const float (&from)[4], const float (&to)[4],
        float radius, Contact* contact = nullptr);
    bool Install(void* motionFunction, const volatile uint32_t* pauseFlags,
        void* cinematicCheck, const volatile float* clockState, uintptr_t registry, uintptr_t resolver);
    void Publish(bool ready, bool menuOpen, HWND window, bool speed, bool fly, float modifier);
    void Stop();
    void WaitForCalls();
    const char* Status();
}
