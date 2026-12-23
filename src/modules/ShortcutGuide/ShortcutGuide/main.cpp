#include "pch.h"

#include "FocusedApp.h"
#include "GuideStore.h"
#include "GuideWindow.h"
#include "ShortcutGuideConstants.h"
#include "ShortcutGuideSettings.h"
#include "trace.h"

#include <common/SettingsAPI/settings_helpers.h>
#include <common/Telemetry/EtwTrace/EtwTrace.h>
#include <common/interop/shared_constants.h>
#include <common/utils/UnhandledExceptionHandler.h>
#include <common/utils/gpo.h>
#include <common/utils/logger_helper.h>

namespace
{
    constexpr wchar_t kInstanceMutexName[] = L"Local\\PowerToys_ShortcutGuide_InstanceMutex";

    struct CommandLine
    {
        DWORD runnerPid = 0;
        bool sendTelemetry = false;
        // For development: show the guide for this executable, and read user guides from this folder.
        std::wstring exePath;
        std::filesystem::path guidesDir;
    };

    // The module interface passes "<runner pid>" or "<runner pid> telemetry".
    CommandLine ParseCommandLine()
    {
        CommandLine result;
        int count = 0;
        const wil::unique_hlocal_ptr<LPWSTR> arguments(CommandLineToArgvW(GetCommandLineW(), &count));
        for (int i = 1; arguments && i < count; ++i)
        {
            const std::wstring_view argument = arguments.get()[i];
            if (argument == L"telemetry")
            {
                result.sendTelemetry = true;
            }
            else if (argument == L"--exe" && i + 1 < count)
            {
                result.exePath = arguments.get()[++i];
            }
            else if (argument == L"--guides-dir" && i + 1 < count)
            {
                result.guidesDir = arguments.get()[++i];
            }
            else if (result.runnerPid == 0)
            {
                result.runnerPid = wcstoul(arguments.get()[i], nullptr, 10);
            }
        }
        return result;
    }

    std::filesystem::path ExecutableDir()
    {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
        return std::filesystem::path(path).parent_path();
    }
}

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int)
{
    // Read this first. Anything slow could let the focus move.
    const HWND foregroundWindow = GetForegroundWindow();

    winrt::init_apartment(winrt::apartment_type::single_threaded);
    LoggerHelpers::init_logger(ShortcutGuideConstants::ModuleKey, L"ShortcutGuide", LogSettings::shortcutGuideLoggerName);
    InitUnhandledExceptionHandler();

    if (powertoys_gpo::getConfiguredShortcutGuideEnabledValue() == powertoys_gpo::gpo_rule_configured_disabled)
    {
        Logger::warn(L"Tried to start with a GPO policy setting the utility to always be disabled. Please contact your systems administrator.");
        return 0;
    }

    Shared::Trace::ETWTrace trace;
    trace.UpdateState(true);
    Trace::RegisterProvider();
    const auto unregister = wil::scope_exit([&trace] {
        trace.Flush();
        Trace::UnregisterProvider();
    });

    const CommandLine commandLine = ParseCommandLine();
    const ShortcutGuideSettings settings = ShortcutGuide::LoadSettings();
    if (commandLine.sendTelemetry)
    {
        Trace::SendSettings(settings);
        return 0;
    }

    const wil::unique_handle mutex(CreateMutexW(nullptr, TRUE, kInstanceMutexName));
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS)
    {
        Logger::warn(L"Shortcut Guide is already running");
        return 0;
    }

    ShortcutGuide::GuideWindowOptions options;
    options.instance = instance;
    options.foregroundWindow = foregroundWindow;
    options.openedByHoldingWin = settings.shouldReactToPressedWinKey;
    options.app = commandLine.exePath.empty() ? ShortcutGuide::DetectFocusedApp(foregroundWindow) : ShortcutGuide::DescribeExecutable(commandLine.exePath);
    if (options.app && ShortcutGuide::IsAppDisabled(settings, options.app->exePath))
    {
        Logger::trace("Shortcut Guide is turned off for the focused app");
        return 0;
    }

    const wil::unique_handle exitEvent(OpenEventW(SYNCHRONIZE, FALSE, CommonSharedConstants::SHORTCUT_GUIDE_EXIT_EVENT));
    const wil::unique_handle runner(commandLine.runnerPid != 0 ? OpenProcess(SYNCHRONIZE, FALSE, commandLine.runnerPid) : nullptr);
    options.exitEvent = exitEvent.get();
    options.runnerProcess = runner.get();

    const std::filesystem::path moduleDir = PTSettingsHelper::get_module_save_folder_location(ShortcutGuideConstants::ModuleKey);
    const std::filesystem::path guidesDir = commandLine.guidesDir.empty() ? moduleDir / L"apps" : commandLine.guidesDir;
    ShortcutGuide::GuideStore store(
        guidesDir,
        ExecutableDir() / L"Assets" / L"ShortcutGuide" / L"Guides",
        (commandLine.guidesDir.empty() ? moduleDir : guidesDir) / L"guide-state.json");

    const auto start = std::chrono::steady_clock::now();
    const std::wstring reason = ShortcutGuide::RunGuideWindow(options, store);
    const auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
    Logger::trace(L"Shortcut Guide closed: {}", reason);
    Trace::SendGuideSession(duration.count(), reason.c_str());
    return 0;
}
