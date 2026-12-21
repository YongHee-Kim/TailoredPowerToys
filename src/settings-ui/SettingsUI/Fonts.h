#pragma once

#include <windows.h>
#include <imgui.h>

namespace SettingsGui
{
    struct AppFonts
    {
        ImFont* bodyFont = nullptr;
        ImFont* displayFont = nullptr;

        static constexpr float kBodyBaseSize = 15.0f;
        static constexpr float kDisplayBaseSize = 22.0f;

        bool LoadEmbeddedFonts(HINSTANCE hInst);
        ImFont* Body() const noexcept;
        ImFont* Display() const noexcept;
    };
}
