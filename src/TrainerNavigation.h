#pragma once
#include "TrainerInputCapture.h"
#include <windows.h>
#include "../ext/ImGui/imgui.h"
#include "../ext/ImGui/imgui_internal.h"
#include "../ext/ImGui/imgui_impl_win32.h"

// Configure before the platform NewFrame. Controller polling stays active so
// the menu can be reopened, but hidden/unfocused menus do not navigate.
namespace TrainerNavigation
{
    inline void Configure(bool menuOpen, HWND window)
    {
        TrainerInputCapture::EnsureInstalled(true);
        TrainerInputCapture::Update(menuOpen, window);
        ImGuiIO& io = ImGui::GetIO();
        const ImGuiConfigFlags flags = ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
        if (menuOpen && GetForegroundWindow() == window)
            io.ConfigFlags |= flags;
        else
            io.ConfigFlags &= ~flags;
    }

    inline void RefreshMousePosition(bool menuOpen, HWND window)
    {
        auto& io = ImGui::GetIO();
        io.ConfigInputTrickleEventQueue = true;
        if (!menuOpen || GetForegroundWindow() != window) return;
        POINT cursor{};
        if (!io.WantSetMousePos && GetCursorPos(&cursor) && ScreenToClient(window, &cursor))
            io.AddMousePosEvent(static_cast<float>(cursor.x), static_cast<float>(cursor.y));
        bool ordered = false;
        for (const auto& event : ImGui::GetCurrentContext()->InputEventsQueue)
        {
            if (event.Type == ImGuiInputEventType_MousePos) continue;
            if (event.Type == ImGuiInputEventType_Key && event.Key.Key >= ImGuiKey_GamepadLStickLeft &&
                event.Key.Key <= ImGuiKey_GamepadRStickDown && event.Key.Down == ImGui::GetKeyData(event.Key.Key)->Down) continue;
            ordered = true; break;
        }
        io.ConfigInputTrickleEventQueue = ordered;
    }

    // Call after ImGui::NewFrame(), using the backend's existing controller poll.
    inline bool ShouldToggleMenu(HWND window)
    {
        static bool chordLatched = false;
        const bool connected = (ImGui::GetIO().BackendFlags & ImGuiBackendFlags_HasGamepad) != 0;
#if IMGUI_VERSION_NUM >= 18700
        const bool left = connected && ImGui::IsKeyDown(ImGuiKey_GamepadL3);
        const bool right = connected && ImGui::IsKeyDown(ImGuiKey_GamepadR3);
#else
        const unsigned int buttons = ImGui_ImplWin32_GetGamepadButtons();
        const bool left = connected && (buttons & 0x0040) != 0;  // XINPUT_GAMEPAD_LEFT_THUMB
        const bool right = connected && (buttons & 0x0080) != 0; // XINPUT_GAMEPAD_RIGHT_THUMB
#endif
        if (!left && !right)
            chordLatched = false;
        else if (left && right && !chordLatched)
        {
            chordLatched = true;
            return GetForegroundWindow() == window;
        }
        return false;
    }
}
