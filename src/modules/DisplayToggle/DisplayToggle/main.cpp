// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "DisplayModels.h"
#include "DisplayToggleSettings.h"
#include "OverlayWindow.h"

#include <shellapi.h>

#include <optional>
#include <string>
#include <string_view>

namespace
{
    struct CliArgs
    {
        std::optional<DisplayToggleCore::TogglePair> mode;
        bool previewMode = false;
        std::optional<DisplayToggleCore::DisplayMode> previewTarget;
        bool noSound = false;
    };

    bool EqualsIgnoreCaseAsciiW(std::wstring_view a, std::wstring_view b) noexcept
    {
        if (a.size() != b.size())
        {
            return false;
        }
        for (size_t i = 0; i < a.size(); ++i)
        {
            const wchar_t ca = (a[i] >= L'A' && a[i] <= L'Z') ? static_cast<wchar_t>(a[i] - L'A' + L'a') : a[i];
            const wchar_t cb = (b[i] >= L'A' && b[i] <= L'Z') ? static_cast<wchar_t>(b[i] - L'A' + L'a') : b[i];
            if (ca != cb)
            {
                return false;
            }
        }
        return true;
    }

    bool StartsWithIgnoreCaseAsciiW(std::wstring_view value, std::wstring_view prefix) noexcept
    {
        if (value.size() < prefix.size())
        {
            return false;
        }
        return EqualsIgnoreCaseAsciiW(value.substr(0, prefix.size()), prefix);
    }

    CliArgs ParseCommandLine()
    {
        CliArgs args;
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv == nullptr)
        {
            return args;
        }

        for (int i = 1; i < argc; ++i)
        {
            const std::wstring_view arg = argv[i];
            if (EqualsIgnoreCaseAsciiW(arg, L"--no-sound"))
            {
                args.noSound = true;
            }
            else if (EqualsIgnoreCaseAsciiW(arg, L"--mode"))
            {
                if (i + 1 < argc)
                {
                    const std::wstring_view next = argv[i + 1];
                    if (!StartsWithIgnoreCaseAsciiW(next, L"--"))
                    {
                        ++i;
                        if (const auto parsed = DisplayToggleCore::ParseTogglePair(next))
                        {
                            args.mode = parsed;
                        }
                    }
                }
            }
            else if (StartsWithIgnoreCaseAsciiW(arg, L"--mode="))
            {
                const std::wstring_view value = arg.substr(7);
                if (const auto parsed = DisplayToggleCore::ParseTogglePair(value))
                {
                    args.mode = parsed;
                }
            }
            else if (EqualsIgnoreCaseAsciiW(arg, L"--preview"))
            {
                args.previewMode = true;
                if (i + 1 < argc)
                {
                    const std::wstring_view next = argv[i + 1];
                    if (!StartsWithIgnoreCaseAsciiW(next, L"--"))
                    {
                        ++i;
                        args.previewTarget = DisplayToggleCore::ParsePreviewMode(next);
                    }
                }
            }
            else if (StartsWithIgnoreCaseAsciiW(arg, L"--preview="))
            {
                args.previewMode = true;
                args.previewTarget = DisplayToggleCore::ParsePreviewMode(arg.substr(10));
            }
        }

        LocalFree(argv);
        return args;
    }

    std::optional<DisplayToggleCore::TogglePair> ReadModeFromEnv()
    {
        constexpr wchar_t kEnvVarName[] = L"DISPLAY_TOGGLE_MODE";
        const DWORD needed = GetEnvironmentVariableW(kEnvVarName, nullptr, 0);
        if (needed == 0)
        {
            return std::nullopt;
        }

        std::wstring buffer(static_cast<size_t>(needed), L'\0');
        const DWORD copied = GetEnvironmentVariableW(kEnvVarName, buffer.data(), needed);
        if (copied == 0 || copied >= needed)
        {
            return std::nullopt;
        }
        buffer.resize(copied);
        return DisplayToggleCore::ParseTogglePair(buffer);
    }

    std::optional<DisplayToggleCore::TogglePair> TogglePairFromInt(int value) noexcept
    {
        switch (value)
        {
        case 1:
            return DisplayToggleCore::TogglePair::Second;
        case 2:
            return DisplayToggleCore::TogglePair::Extend;
        case 3:
            return DisplayToggleCore::TogglePair::Duplicate;
        default:
            return std::nullopt;
        }
    }
}

int WINAPI wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE /*hPrevInstance*/, _In_ LPWSTR /*lpCmdLine*/, _In_ int /*nCmdShow*/)
{
    const CliArgs cli = ParseCommandLine();
    const DisplayToggleCore::DisplayToggleSettings settings =
        DisplayToggleCore::LoadSettings(DisplayToggleCore::GetDefaultSettingsPath());

    DisplayToggleApp::OverlayOptions options;
    options.playSound = !cli.noSound && settings.playSound;
    options.initialSnapshot = DisplayToggleCore::QueryDisplaySnapshot();

    if (cli.previewMode)
    {
        options.previewMode = true;
        options.initialLaunchSucceeded = true;
        if (cli.previewTarget.has_value())
        {
            options.targetMode = *cli.previewTarget;
        }
        else if (options.initialSnapshot.has_value())
        {
            options.targetMode = DisplayToggleCore::ClassifyMode(*options.initialSnapshot)
                                     .value_or(DisplayToggleCore::DisplayMode::PcScreen);
        }
        else
        {
            options.targetMode = DisplayToggleCore::DisplayMode::PcScreen;
        }
    }
    else
    {
        DisplayToggleCore::TogglePair pair = DisplayToggleCore::TogglePair::Second;
        if (cli.mode.has_value())
        {
            pair = *cli.mode;
        }
        else if (const auto envMode = ReadModeFromEnv(); envMode.has_value())
        {
            pair = *envMode;
        }
        else if (const auto settingsMode = TogglePairFromInt(settings.toggleMode); settingsMode.has_value())
        {
            pair = *settingsMode;
        }

        options.previewMode = false;
        options.targetMode = DisplayToggleCore::ChooseTargetMode(pair);
        options.initialLaunchSucceeded = DisplayToggleCore::LaunchDisplaySwitch(options.targetMode);
    }

    DisplayToggleApp::OverlayWindow window(hInstance, std::move(options));
    return window.Run();
}
