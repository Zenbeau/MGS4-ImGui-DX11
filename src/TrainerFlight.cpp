#define WIN32_LEAN_AND_MEAN
#include "TrainerFlight.h"
#include "NpcSpawn.h"
#include "globals.h"
#include "../ext/MinHook/MinHook.h"
#include <Xinput.h>
#include <cmath>
#include <algorithm>

bool ReadMovementController(XINPUT_STATE& state);
extern "C" uintptr_t controlledPlayerMotion = 0;

namespace TrainerFlight
{
    std::atomic<unsigned> guardReason{static_cast<unsigned>(Guard::Initializing)};
    std::atomic<unsigned long long> appliedSteps{0};
    static std::atomic<bool> ready{false}, menu{false}, speedEnabled{false}, flyEnabled{false}, stopping{false};
    static std::atomic<HWND> gameWindow{nullptr};
    static std::atomic<float> speedModifier{200.0f};
    static std::atomic<unsigned> callbacks{0};
    static const volatile uint32_t* nativePauseFlags{};
    using CinematicCheck = bool(__fastcall*)();
    static CinematicCheck isCinematic{};
    static const volatile float* nativeClock{};
    static uintptr_t playerRegistry{};
    static uintptr_t hoverMotion{};
    static float hoverHeight{};
    using CollisionMask = unsigned(__fastcall*)(uintptr_t);
    using Sweep = int(__fastcall*)(unsigned, uintptr_t, const float*, const float*, float, int, int);
    using FirstHit = int(__fastcall*)();
    using GetHit = uintptr_t(__fastcall*)(int);
    using ClipHit = void(__fastcall*)(uintptr_t, const float*, const float*, float*);
    static CollisionMask collisionMask{};
    static Sweep sweep{};
    static FirstHit firstHit{};
    static GetHit getHit{};
    static ClipHit clipHit{};
    using ContactNormal = void(__fastcall*)(uintptr_t, float*, uintptr_t);
    static ContactNormal contactNormal{};
    std::atomic<unsigned long long> blockedVerticalSteps{0};

    static int SweepMotion(uintptr_t motion, const float* from, const float* to, float radius)
    {
        return sweep(collisionMask(motion), *reinterpret_cast<uintptr_t*>(motion + 0x168),
            from, to, radius, *reinterpret_cast<short*>(motion + 6), *reinterpret_cast<int*>(motion));
    }

    SweepResult SweepSphere(uintptr_t motion, const float (&from)[4], const float (&to)[4],
        float radius, Contact* contact)
    {
        const int count = SweepMotion(motion, from, to, radius);
        if (count < 0) return SweepResult::Invalid;
        if (!count) return SweepResult::Clear;
        if (contact)
        {
            const int index = firstHit();
            if (index < 0) return SweepResult::Invalid;
            const auto hit = getHit(index);
            if (!hit) return SweepResult::Invalid;
            alignas(16) float center[4]{}, surface[16]{};
            clipHit(hit, from, to, center);
            contactNormal(motion, surface, hit);
            *contact = { center[1], surface[1] };
        }
        return SweepResult::Blocked;
    }

    static float ResolveVerticalStep(uintptr_t motion, float requested)
    {
        if (requested == 0.0f) return 0.0f;
        const float radius = (std::max)(1.0f, static_cast<float>(*reinterpret_cast<short*>(motion + 0x154)));
        const float halfHeight = (std::max)(radius, static_cast<float>(*reinterpret_cast<short*>(motion + 0x152)));
        float allowed = requested;
        // Sweep both ends of the upright player capsule, including its feet and head.
        // Every step starts at the last accepted height, never an accumulated blocked target.
        for (int end : {-1, 1}) {
            alignas(16) float from[4] = {
                *reinterpret_cast<float*>(motion + 0x10), hoverHeight + end * (halfHeight - radius),
                *reinterpret_cast<float*>(motion + 0x18), 1.0f };
            alignas(16) float to[4] = {from[0], from[1] + allowed, from[2], 1.0f};
            const int count = SweepMotion(motion, from, to, radius);
            if (count <= 0) continue;
            int index = firstHit();
            if (index < 0) { allowed = 0.0f; break; }
            for (int i = 0; i < count && index >= 0; ++i) {
                const uintptr_t hit = getHit(index);
                if (!hit) { allowed = 0.0f; break; }
                alignas(16) float contact[16]{};
                contactNormal(motion, contact, hit);
                // Contacts being left (e.g. the floor during ascent) must not block flight.
                if (contact[1] * requested < -0.0001f) {
                    alignas(16) float clipped[4]{};
                    clipHit(hit, from, to, clipped);
                    float distance = (std::max)(0.0f, std::abs(clipped[1] - from[1]) - 1.0f);
                    distance = (std::min)(std::abs(allowed), distance);
                    allowed = std::copysign(distance, requested);
                }
                index = *reinterpret_cast<const signed char*>(hit + 0xE);
            }
        }
        if (std::abs(allowed) + 0.01f < std::abs(requested)) ++blockedVerticalSteps;
        return allowed;
    }

    static uintptr_t FindPlayerMotion()
    {
        __try {
            if (!playerRegistry) return 0;
            for (unsigned i = 0; i < 24; ++i) {
                const uintptr_t entry = playerRegistry + (i + 1) * 0x80;
                if (*reinterpret_cast<const volatile BYTE*>(playerRegistry + 0xC81 + i) &&
                    *reinterpret_cast<const volatile int*>(entry + 0x68) == 0)
                    return *reinterpret_cast<const volatile uintptr_t*>(entry + 8);
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) {}
        return 0;
    }
    using MotionFunction = void(__fastcall*)(uintptr_t, float);
    static MotionFunction originalMotion{};
    static thread_local bool inMotion = false;
    static uintptr_t lastMotion{};
    static uint64_t lastStepStamp{};

    static Guard CheckGuard(uintptr_t motion)
    {
        if (stopping.load() || !ready.load()) return Guard::Initializing;
        if (!speedEnabled.load() && !flyEnabled.load()) return Guard::Disabled;
        const HWND window = gameWindow.load();
        if (!window || GetForegroundWindow() != window) return Guard::Unfocused;
        __try
        {
            if (!nativePauseFlags || !isCinematic || !nativeClock) return Guard::InvalidState;
            if (*nativePauseFlags) return Guard::GamePaused;
            // Use the game's native cinematic-mode predicate (+41C70). Demo
            // objects and even active playback can belong to playable background
            // sequences; neither is sufficient to decide that input is locked.
            if (isCinematic()) return Guard::Cutscene;
            const float seconds = nativeClock[0];
            if (!std::isfinite(seconds) || seconds <= 0.0f) return Guard::NoGameplayTime;
            if (!motion || motion != FindPlayerMotion())
                return Guard::NoPlayer;
            for (unsigned axis = 0; axis < 3; ++axis)
                if (!std::isfinite(*reinterpret_cast<const float*>(motion + 0x10 + axis * 4))) return Guard::InvalidState;
        }
        __except(EXCEPTION_EXECUTE_HANDLER) { return Guard::InvalidState; }
        return menu.load() ? Guard::TrainerMenu : Guard::Active;
    }

    static void BuildInput(float& x, float& z, float& vertical)
    {
        float stickX = 0.0f, stickY = 0.0f;
        bool controllerMove = false;
        XINPUT_STATE state{};
        if (ReadMovementController(state))
        {
            const auto& pad = state.Gamepad;
            controllerMove = (pad.wButtons & XINPUT_GAMEPAD_B) != 0; // PlayStation Circle
            if (flyEnabled.load())
            {
                if (pad.wButtons & XINPUT_GAMEPAD_DPAD_UP) vertical += 1.0f;
                if (pad.wButtons & XINPUT_GAMEPAD_DPAD_DOWN) vertical -= 1.0f;
            }
            const float sx = static_cast<float>(pad.sThumbLX), sy = static_cast<float>(pad.sThumbLY);
            const float magnitude = std::sqrt(sx * sx + sy * sy);
            if (magnitude > XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE)
            {
                const float amount = (std::min)(1.0f, (magnitude - XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) /
                    (32767.0f - XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE));
                stickX = sx / magnitude * amount;
                stickY = sy / magnitude * amount;
            }
        }
        if (flyEnabled.load())
        {
            if (GetAsyncKeyState('X') & 0x8000) vertical += 1.0f;
            if (GetAsyncKeyState('Y') & 0x8000) vertical -= 1.0f;
        }
        vertical = (std::clamp)(vertical, -1.0f, 1.0f);
        if (!speedEnabled.load()) return;
        float forwardX = 0.0f, forwardZ = 0.0f;
        __try
        {
            if (!pitch) return;
            forwardX = *reinterpret_cast<const float*>(pitch + 8);
            forwardZ = -*reinterpret_cast<const float*>(pitch);
        }
        __except(EXCEPTION_EXECUTE_HANDLER) { return; }
        const float length = std::sqrt(forwardX * forwardX + forwardZ * forwardZ);
        if (!std::isfinite(length) || length < 0.0001f) return;
        forwardX /= length; forwardZ /= length;
        if (GetAsyncKeyState(VK_CAPITAL) & 0x8000) { x += forwardX; z += forwardZ; }
        if (controllerMove)
        {
            x += forwardX * stickY - forwardZ * stickX;
            z += forwardZ * stickY + forwardX * stickX;
        }
        const float amount = std::sqrt(x * x + z * z);
        if (amount > 1.0f) { x /= amount; z /= amount; }
    }

    static void ApplyInput(uintptr_t motion, float& x, float& z, float& vertical)
    {
        const uint64_t stamp = *reinterpret_cast<const volatile uint64_t*>(reinterpret_cast<uintptr_t>(nativeClock) + 0x68);
        if (lastMotion == motion && lastStepStamp == stamp) return;
        lastMotion = motion; lastStepStamp = stamp;
        BuildInput(x, z, vertical);
        // Preserve the original modifier's distance at 60 Hz without tying it to Present frequency.
        const float seconds = nativeClock[0];
        float amount = speedModifier.load() * (std::min)(seconds, 0.05f) * 60.0f;
        if (GetAsyncKeyState('Z') & 0x8000) amount *= 2.0f;
        else if (GetAsyncKeyState('C') & 0x8000) amount *= 0.5f;
        x *= amount; z *= amount; vertical *= amount;
        if (x != 0.0f || z != 0.0f || vertical != 0.0f) ++appliedSteps;
    }

    static void FaceMovement(uintptr_t motion, float x, float z)
    {
        if (!std::isfinite(x) || !std::isfinite(z) || x * x + z * z < 0.000001f) return;
        // Native rendering uses a 16-bit turn. Snake faces the model's +Z axis:
        // forward = (sin(yaw), cos(yaw)). Set both current and target yaw so
        // native interpolation does not pull the player back toward the old heading.
        constexpr float radiansToTurns = 65536.0f / 6.2831853071795864769f;
        const auto yaw = static_cast<uint16_t>(static_cast<int32_t>(std::lround(std::atan2(x, z) * radiansToTurns)));
        *reinterpret_cast<uint16_t*>(motion + 0x52) = yaw;
        *reinterpret_cast<uint16_t*>(motion + 0x5A) = yaw;
        // PlayerControl_UpdateMotionAndHeading (+96A240) owns the persistent
        // current/target body headings at controlState+F68..F6E; motion is
        // embedded at controlState+60. Keep these synchronized as well so the
        // next idle update does not restore the pre-movement facing direction.
        auto* bodyHeadings = reinterpret_cast<uint16_t*>(motion + 0xF08);
        for (unsigned i = 0; i < 4; ++i) bodyHeadings[i] = yaw;
    }

    static void __fastcall HookMotion(uintptr_t motion, float deltaTime)
    {
        struct Scope { Scope(){++callbacks;} ~Scope(){--callbacks;} } scope;
        const uintptr_t player = FindPlayerMotion();
        controlledPlayerMotion = player;
        if (player) pCoords = player + 0x10;
        if (inMotion || !motion || motion != player)
        {
            if (!inMotion && motion && player && motion != player && !stopping.load() && ready.load() &&
                nativePauseFlags && !*nativePauseFlags && deltaTime > 0.f &&
                NpcSpawn::GuardVampMotion(motion, deltaTime, originalMotion)) return;
            originalMotion(motion, deltaTime);
            return;
        }
        // Service spawns on the controlled player's update thread even with
        // speed and flight disabled. Never run stage scripts during a pause.
        if (!stopping.load() && ready.load() && nativePauseFlags && !*nativePauseFlags &&
            nativeClock && nativeClock[0] > 0.0f)
            NpcSpawn::ProcessQueue(motion);
        const Guard guard = CheckGuard(motion);
        guardReason.store(static_cast<unsigned>(guard));
        // The trainer menu blocks movement commands, but Fly still maintains
        // altitude. All native pause/cutscene/focus/player checks remain required.
        const bool hoverOnly = guard == Guard::TrainerMenu && flyEnabled.load();
        if (guard != Guard::Active && !hoverOnly) { lastMotion = hoverMotion = 0; originalMotion(motion, deltaTime); return; }
        float x=0.0f, z=0.0f, vertical=0.0f;
        if (!hoverOnly) ApplyInput(motion, x, z, vertical);
        else {
            lastMotion = 0;
            // Do not carry the previous Speed step into the open menu.
            *reinterpret_cast<float*>(motion + 0x20) = 0.0f;
            *reinterpret_cast<float*>(motion + 0x28) = 0.0f;
        }
        const bool fly = flyEnabled.load();
        auto& flags = *reinterpret_cast<uint64_t*>(motion + 0x180);
        const bool originalGravitySuppressed = (flags & 0x20) != 0;
        if (fly)
        {
            if (hoverMotion != motion) { hoverMotion = motion; hoverHeight = *reinterpret_cast<float*>(motion + 0x14); }
            // Resolve the trainer step while still on the native player-update thread.
            vertical = ResolveVerticalStep(motion, vertical);
            hoverHeight += vertical;
            flags |= 0x20; // Native gravity exclusion, retaining collision and world registration.
            *reinterpret_cast<float*>(motion + 0x34) = 0.0f;
            *reinterpret_cast<float*>(motion + 0x24) = vertical;
        }
        else hoverMotion = 0;
        if (x != 0.0f || z != 0.0f)
        {
            *reinterpret_cast<float*>(motion + 0x20) = x;
            *reinterpret_cast<float*>(motion + 0x28) = z;
            FaceMovement(motion, x, z);
        }
        inMotion = true;
        originalMotion(motion, deltaTime);
        inMotion = false;
        // No gravity override survives the native call, a guard transition, or unload.
        if (fly) {
            // Native ground contact can raise the player on slopes or steps. Accept
            // that upward correction before restoring our temporary gravity bit;
            // never lower the hover height just because the ground falls away.
            const float nativeHeight = *reinterpret_cast<float*>(motion + 0x14);
            const bool grounded = (flags & 0x800001220ULL) == 0x800000220ULL &&
                *reinterpret_cast<uintptr_t*>(motion + 0x70) != 0;
            if (grounded && std::isfinite(nativeHeight))
                hoverHeight = (std::max)(hoverHeight, nativeHeight);
            flags = (flags & ~uint64_t(0x20)) | (originalGravitySuppressed ? 0x20 : 0);
            // The ground solver can discard the requested Y step. Apply flight height
            // after it, and move its interpolation history and rendered transform equally.
            const float correction = hoverHeight - *reinterpret_cast<float*>(motion + 0x14);
            *reinterpret_cast<float*>(motion + 0x14) = hoverHeight;
            *reinterpret_cast<float*>(motion + 0x44) += correction;
            *reinterpret_cast<float*>(motion + 0x204) += correction;
            const uintptr_t object = *reinterpret_cast<uintptr_t*>(motion + 0x198);
            if (object) *reinterpret_cast<float*>(object + 0x54) += correction;
            *reinterpret_cast<float*>(motion + 0x34) = 0.0f;
        }
    }

    bool Install(void* motionFunction, const volatile uint32_t* pauseFlags,
        void* cinematicCheck, const volatile float* clockState, uintptr_t registry, uintptr_t resolver)
    {
        // Follow the verified call sites in CharacterMotion_ResolveMovementAndGround.
        const auto target = [resolver](uintptr_t offset) -> uintptr_t {
            const uintptr_t call = resolver + offset;
            return resolver && *reinterpret_cast<const BYTE*>(call) == 0xE8 ?
                call + 5 + *reinterpret_cast<const int32_t*>(call + 1) : 0;
        };
        collisionMask = reinterpret_cast<CollisionMask>(target(0x27));
        sweep = reinterpret_cast<Sweep>(target(0x76));
        firstHit = reinterpret_cast<FirstHit>(target(0x8A));
        getHit = reinterpret_cast<GetHit>(target(0x93));
        clipHit = reinterpret_cast<ClipHit>(target(0x2B3));
        contactNormal = reinterpret_cast<ContactNormal>(target(0x2C5));
        if (!collisionMask || !sweep || !firstHit || !getHit || !clipHit || !contactNormal) return false;
        playerRegistry=registry;
        nativePauseFlags=pauseFlags; isCinematic=reinterpret_cast<CinematicCheck>(cinematicCheck); nativeClock=clockState;
        return motionFunction && pauseFlags && cinematicCheck && clockState && registry &&
            MH_CreateHook(motionFunction, reinterpret_cast<void*>(HookMotion), reinterpret_cast<void**>(&originalMotion)) == MH_OK;
    }
    void Publish(bool isReady, bool menuOpen, HWND window, bool speed, bool fly, float modifier)
    {
        ready.store(isReady); menu.store(menuOpen); gameWindow.store(window);
        speedEnabled.store(speed); flyEnabled.store(fly);
        speedModifier.store(std::isfinite(modifier) ? (std::clamp)(modifier, 0.0f, 400.0f) : 0.0f);
        guardReason.store(static_cast<unsigned>(CheckGuard(pCoords ? pCoords - 0x10 : 0)));
    }
    void Stop() { stopping.store(true); ready.store(false); }
    void WaitForCalls() { while(callbacks.load()) Sleep(1); }
    const char* Status()
    {
        switch(static_cast<Guard>(guardReason.load()))
        {
        case Guard::Active: return "Movement ready";
        case Guard::Disabled: return "";
        case Guard::Initializing: return "Movement paused: trainer initializing or unloading";
        case Guard::TrainerMenu: return "Movement paused: trainer menu is open";
        case Guard::Unfocused: return "Movement paused: game window is not focused";
        case Guard::GamePaused: return "Movement paused: game menu or pause screen";
        case Guard::Cutscene: return "Movement paused: cutscene";
        case Guard::NoPlayer: return "Movement waiting for the player update";
        case Guard::NoGameplayTime: return "Movement paused: gameplay timer stopped";
        default: return "Movement paused: player state unavailable";
        }
    }
}
