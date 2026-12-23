#pragma once

// The Overseer colours and the light/dark choice, shared by every PowerToys window.
// See docs/specs/visual-identity.md. Needs dwmapi.lib, advapi32.lib, shell32.lib and ole32.lib, and no UI framework.

#include <windows.h>
#include <dwmapi.h>
#include <shlobj.h>

#include <cstdint>
#include <string>
#include <string_view>

#include "../SettingsAPI/settings_root.h"

namespace Overseer
{
    // Colours are 0xRRGGBB.
    struct Palette
    {
        uint32_t bgVoid;
        uint32_t bgPanel;
        uint32_t bgRaised;
        uint32_t lineDim;
        uint32_t fgMid;
        uint32_t fgPrimary;
        uint32_t fgHot;
        uint32_t accentFill;
        uint32_t accentHover;
        uint32_t onAccent;
        uint32_t accentEdge;
        uint32_t stateWarn;
        uint32_t stateError;
        uint32_t scrim;
        float scrimAlpha;
        float offAlpha; // Text of something that is off stays readable (4.5:1) at this opacity.
        bool light;
    };

    inline constexpr Palette kDark{
        .bgVoid = 0x08111FU,
        .bgPanel = 0x0E1B30U,
        .bgRaised = 0x152742U,
        .lineDim = 0x2C4A78U,
        .fgMid = 0x8FA8CCU,
        .fgPrimary = 0xF5C518U,
        .fgHot = 0xFFF1B0U,
        .accentFill = 0xF5C518U,
        .accentHover = 0xFFF1B0U,
        .onAccent = 0x08111FU,
        .accentEdge = 0xF5C518U,
        .stateWarn = 0xFF9F43U,
        .stateError = 0xFF5A4DU,
        .scrim = 0x08111FU,
        .scrimAlpha = 0.72f,
        .offAlpha = 0.75f,
        .light = false,
    };

    // Yellow text can't be read on a light window, so headings are blue and yellow is only a fill with a blue edge.
    inline constexpr Palette kLight{
        .bgVoid = 0xE6EDF7U,
        .bgPanel = 0xF7FAFEU,
        .bgRaised = 0xD3DFF0U,
        .lineDim = 0x93AACBU,
        .fgMid = 0x3A5074U,
        .fgPrimary = 0x1A47A0U,
        .fgHot = 0x0B1A33U,
        .accentFill = 0xF5C518U,
        .accentHover = 0xFFD84AU,
        .onAccent = 0x08111FU,
        .accentEdge = 0x1A47A0U,
        .stateWarn = 0x7D4E00U,
        .stateError = 0xB5123BU,
        .scrim = 0x0B1A33U,
        .scrimAlpha = 0.60f,
        .offAlpha = 0.85f,
        .light = true,
    };

    constexpr COLORREF ToColorRef(uint32_t rgb) noexcept
    {
        return RGB(static_cast<BYTE>((rgb >> 16) & 0xFFU), static_cast<BYTE>((rgb >> 8) & 0xFFU), static_cast<BYTE>(rgb & 0xFFU));
    }

    // "theme" in the general settings.json.
    enum class Preference
    {
        System,
        Light,
        Dark,
    };

    constexpr std::string_view ToString(Preference preference) noexcept
    {
        return preference == Preference::Light ? "light" : preference == Preference::Dark ? "dark" : "system";
    }

    // Reads the top-level "theme" of the general settings. Anything else than "light" or "dark" follows Windows.
    inline Preference ParsePreference(std::string_view json) noexcept
    {
        int depth = 0;
        bool isTheme = false; // The last string at the top level was the name "theme".
        for (size_t i = 0; i < json.size(); ++i)
        {
            const char c = json[i];
            if (c == '{' || c == '[')
            {
                ++depth;
                isTheme = false;
            }
            else if (c == '}' || c == ']')
            {
                --depth;
            }
            else if (c == ',')
            {
                isTheme = false;
            }
            else if (c == '"')
            {
                const size_t start = ++i;
                while (i < json.size() && json[i] != '"')
                {
                    i += json[i] == '\\' ? 2 : 1;
                }
                if (i >= json.size())
                {
                    break;
                }
                const std::string_view text = json.substr(start, i - start);
                if (isTheme)
                {
                    return text == "light" ? Preference::Light : text == "dark" ? Preference::Dark : Preference::System;
                }
                // A name is followed by a colon, a value isn't.
                const size_t next = json.find_first_not_of(" \t\r\n", i + 1);
                isTheme = depth == 1 && text == "theme" && next != std::string_view::npos && json[next] == ':';
            }
        }
        return Preference::System;
    }

    inline Preference ReadPreference()
    {
        PWSTR folder = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &folder)))
        {
            CoTaskMemFree(folder);
            return Preference::System;
        }
        const std::wstring path = std::wstring(folder) + L"\\" + PTSettingsHelper::settings_root_folder + L"\\settings.json";
        CoTaskMemFree(folder);

        const HANDLE file = CreateFileW(
            path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            return Preference::System;
        }
        std::string json;
        constexpr size_t kMaxBytes = 1024U * 1024U;
        char chunk[4096]{};
        DWORD read = 0;
        while (json.size() < kMaxBytes && ReadFile(file, chunk, sizeof(chunk), &read, nullptr) && read > 0)
        {
            json.append(chunk, read);
        }
        CloseHandle(file);
        return ParsePreference(json);
    }

    inline bool IsWindowsLight() noexcept
    {
        DWORD value = 1; // Windows is light until the user changes it.
        DWORD size = sizeof(value);
        RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme",
            RRF_RT_REG_DWORD,
            nullptr,
            &value,
            &size);
        return value != 0;
    }

    inline const Palette& Choose(Preference preference, bool windowsIsLight) noexcept
    {
        const bool light = preference == Preference::Light || (preference == Preference::System && windowsIsLight);
        return light ? kLight : kDark;
    }

    namespace Detail
    {
        inline const Palette* g_current = nullptr;
    }

    // Reads the setting again. Returns true when the colours changed. Call it on the UI thread.
    inline bool Refresh()
    {
        const Palette* chosen = &Choose(ReadPreference(), IsWindowsLight());
        const bool changed = Detail::g_current != nullptr && Detail::g_current != chosen;
        Detail::g_current = chosen;
        return changed;
    }

    inline const Palette& Current()
    {
        if (Detail::g_current == nullptr)
        {
            Refresh();
        }
        return *Detail::g_current;
    }

    // The settings window sends this to all windows after it saved another choice.
    inline UINT ChangedMessage() noexcept
    {
        static const UINT message = RegisterWindowMessageW(L"PowerToys_ColorSchemeChanged");
        return message;
    }

    inline void NotifyChanged() noexcept
    {
        PostMessageW(HWND_BROADCAST, ChangedMessage(), 0, 0);
    }

    // Title bar and border. Call it once before the window is shown.
    inline void ApplyWindowChrome(HWND hwnd)
    {
        if (hwnd == nullptr)
        {
            return;
        }
        // Attribute numbers, because older Windows headers don't name all of them.
        constexpr DWORD kUseImmersiveDarkMode = 20;
        constexpr DWORD kCornerPreference = 33;
        constexpr DWORD kBorderColor = 34;
        constexpr DWORD kCaptionColor = 35;
        constexpr DWORD kRound = 2;

        const Palette& p = Current();
        const BOOL dark = p.light ? FALSE : TRUE;
        const COLORREF border = ToColorRef(p.lineDim);
        const COLORREF caption = ToColorRef(p.bgVoid);
        DwmSetWindowAttribute(hwnd, kUseImmersiveDarkMode, &dark, sizeof(dark));
        DwmSetWindowAttribute(hwnd, kCornerPreference, &kRound, sizeof(kRound));
        DwmSetWindowAttribute(hwnd, kBorderColor, &border, sizeof(border));
        DwmSetWindowAttribute(hwnd, kCaptionColor, &caption, sizeof(caption));

        // Lets the message through when this window belongs to an elevated process and the settings window doesn't.
        ChangeWindowMessageFilterEx(hwnd, ChangedMessage(), MSGFLT_ALLOW, nullptr);
    }

    // Call it for every message of a top-level window. Returns true when the colours changed: draw the window again.
    inline bool OnWindowMessage(HWND hwnd, UINT message, WPARAM wParam)
    {
        const bool check = message == WM_SETTINGCHANGE || message == ChangedMessage() ||
                           (message == WM_ACTIVATE && LOWORD(wParam) != WA_INACTIVE);
        if (!check || !Refresh())
        {
            return false;
        }
        ApplyWindowChrome(hwnd);
        return true;
    }
}
