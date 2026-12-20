#include "pch.h"

#include "ClipboardHelper.h"
#include "ColorFormatEngine.h"
#include "ColorPickerSettings.h"
#include "EditorWindow.h"
#include "PickerOverlay.h"

#include <common/Display/dpi_aware.h>
#include <common/interop/shared_constants.h>
#include <common/logger/logger.h>
#include <common/SettingsAPI/FileWatcher.h>
#include <common/utils/logger_helper.h>
#include <common/utils/process_path.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>

namespace
{
    constexpr wchar_t kSingleInstanceMutexName[] = L"Local\\PowerToys_ColorPickerUI_InstanceMutex";

    std::atomic<int64_t> g_lastSelfWriteMs{ 0 };

    int64_t SteadyNowMs() noexcept
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    LONG WINAPI UnhandledExceptionRestoreFilter(EXCEPTION_POINTERS* /*exceptionInfo*/)
    {
        ColorPickerUI::PickerOverlay::EmergencyRestore();
        return EXCEPTION_EXECUTE_HANDLER;
    }

    wil::unique_handle OpenParentProcessFromCommandLine()
    {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv == nullptr)
        {
            return {};
        }

        wil::unique_handle processHandle;
        if (argc >= 2 && argv[1] != nullptr && argv[1][0] != L'\0')
        {
            wchar_t* endPtr = nullptr;
            const unsigned long pid = wcstoul(argv[1], &endPtr, 10);
            if (pid > 0 && endPtr != argv[1] && *endPtr == L'\0')
            {
                processHandle.reset(OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid)));
                if (!processHandle)
                {
                    Logger::warn(L"Failed to open parent Runner process PID {}: {}", pid, GetLastError());
                }
            }
        }

        LocalFree(argv);
        return processHandle;
    }
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, PWSTR /*pCmdLine*/, int /*nCmdShow*/)
{
    // Enable Per-Monitor V2 DPI awareness before any window/DC creation.
    DPIAware::EnableDPIAwarenessForThisProcess();

    // Ensure Assets\ColorPicker\* resolves cleanly relative to the executable folder.
    const std::wstring exeFolder = get_module_folderpath();
    if (!exeFolder.empty())
    {
        SetCurrentDirectoryW(exeFolder.c_str());
    }

    winrt::init_apartment(winrt::apartment_type::single_threaded);
    LoggerHelpers::init_logger(L"ColorPicker", L"ColorPickerUI", "ColorPickerUI");

    // Single-instance guard.
    wil::unique_mutex_nothrow singleInstanceMutex(CreateMutexW(nullptr, TRUE, kSingleInstanceMutexName));
    if (!singleInstanceMutex || GetLastError() == ERROR_ALREADY_EXISTS)
    {
        Logger::info(L"ColorPickerUI is already running; exiting duplicate instance.");
        return 0;
    }

    std::atexit(ColorPickerUI::PickerOverlay::EmergencyRestore);
    SetUnhandledExceptionFilter(UnhandledExceptionRestoreFilter);

    wil::com_ptr<ID2D1Factory> d2dFactory;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory.put())))
    {
        Logger::error(L"Failed to create Direct2D factory.");
        return 1;
    }

    wil::com_ptr<IDWriteFactory> dwriteFactory;
    if (FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dwriteFactory.put()))))
    {
        Logger::error(L"Failed to create DirectWrite factory.");
        return 1;
    }

    const std::filesystem::path settingsPath = ColorPickerCore::GetSettingsFilePath();
    const std::filesystem::path historyPath = ColorPickerCore::GetHistoryFilePath();

    // Record self-write timestamp before auto-creating missing settings.json.
    if (!std::filesystem::exists(settingsPath))
    {
        g_lastSelfWriteMs.store(SteadyNowMs());
    }
    ColorPickerCore::ColorPickerSettings settings = ColorPickerCore::LoadSettingsFromFile(settingsPath, true);
    std::vector<ColorPickerCore::RgbColor> history = ColorPickerCore::LoadColorHistoryFromFile(historyPath);

    std::unique_ptr<ColorPickerUI::EditorWindow> editor;
    std::unique_ptr<ColorPickerUI::PickerOverlay> overlay;

    auto handlePickedAction = [&](ColorPickerCore::ClickAction action, ColorPickerCore::RgbColor color) {
        if (action == ColorPickerCore::ClickAction::Close)
        {
            return;
        }

        const std::string formatStr = ColorPickerCore::ResolveCopiedFormatString(settings);
        const std::wstring formatted = ColorPickerCore::FormatColorW(color, formatStr);
        ColorPickerUI::CopyTextToClipboard(editor ? editor->GetHwnd() : nullptr, formatted);

        ColorPickerCore::PrependColorHistory(history, color, settings.colorHistoryLimit);
        ColorPickerCore::SaveColorHistoryToFile(historyPath, history);

        if (editor)
        {
            editor->SetState(settings, history);
            if (action == ColorPickerCore::ClickAction::PickColorThenEditor)
            {
                editor->ShowWithColor(color);
            }
        }
    };

    overlay = std::make_unique<ColorPickerUI::PickerOverlay>(
        hInstance,
        d2dFactory.get(),
        dwriteFactory.get(),
        handlePickedAction);

    ColorPickerUI::EditorWindow::Callbacks callbacks{};
    callbacks.onPickColor = [&]() {
        overlay->Start(settings);
    };
    callbacks.onActivateRequested = [&]() {
        if (settings.activationAction == ColorPickerCore::ActivationAction::OpenEditor)
        {
            if (overlay->IsActive())
            {
                overlay->Stop();
            }
            if (!history.empty())
            {
                editor->ShowWithColor(history.front());
            }
            else
            {
                editor->ShowWindowIfNeeded();
            }
        }
        else
        {
            overlay->Start(settings);
        }
    };
    callbacks.onSettingsFileChanged = [&]() {
        settings = ColorPickerCore::LoadSettingsFromFile(settingsPath, false);
        editor->SetState(settings, history);
        overlay->UpdateSettings(settings);
    };
    callbacks.onRemoveHistory = [&](size_t index) {
        if (index < history.size())
        {
            history.erase(history.begin() + static_cast<ptrdiff_t>(index));
            ColorPickerCore::SaveColorHistoryToFile(historyPath, history);
            editor->SetState(settings, history);
        }
    };
    callbacks.onExitRequested = [&]() {
        overlay->Stop();
    };

    editor = std::make_unique<ColorPickerUI::EditorWindow>(
        hInstance,
        d2dFactory.get(),
        dwriteFactory.get(),
        settingsPath,
        std::move(callbacks));

    if (!editor->Create())
    {
        return 1;
    }

    editor->SetState(settings, history);
    const HWND appHwnd = editor->GetHwnd();

    // Watch settings.json with 500 ms self-write suppression and debounced UI reload.
    std::unique_ptr<FileWatcher> settingsWatcher = std::make_unique<FileWatcher>(
        settingsPath.wstring(),
        [appHwnd]() {
            const int64_t elapsed = SteadyNowMs() - g_lastSelfWriteMs.load();
            if (elapsed >= 0 && elapsed < 500)
            {
                return;
            }
            PostMessageW(appHwnd, ColorPickerUI::EditorWindow::WM_APP_SETTINGS_CHANGED, 0, 0);
        });

    wil::unique_event_nothrow stopEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    wil::unique_event_nothrow showEvent(CreateEventW(nullptr, FALSE, FALSE, CommonSharedConstants::SHOW_COLOR_PICKER_SHARED_EVENT));
    wil::unique_event_nothrow terminateEvent(CreateEventW(nullptr, FALSE, FALSE, CommonSharedConstants::TERMINATE_COLOR_PICKER_SHARED_EVENT));
    wil::unique_event_nothrow telemetryEvent(CreateEventW(nullptr, FALSE, FALSE, CommonSharedConstants::COLOR_PICKER_SEND_SETTINGS_TELEMETRY_EVENT));
    wil::unique_handle parentProcess = OpenParentProcessFromCommandLine();

    std::vector<HANDLE> waitHandles;
    if (stopEvent)
    {
        waitHandles.push_back(stopEvent.get());
    }
    if (showEvent)
    {
        waitHandles.push_back(showEvent.get());
    }
    if (terminateEvent)
    {
        waitHandles.push_back(terminateEvent.get());
    }
    if (telemetryEvent)
    {
        waitHandles.push_back(telemetryEvent.get());
    }
    if (parentProcess)
    {
        waitHandles.push_back(parentProcess.get());
    }

    std::thread ipcThread([&]() {
        while (!waitHandles.empty())
        {
            const DWORD result = WaitForMultipleObjects(
                static_cast<DWORD>(waitHandles.size()),
                waitHandles.data(),
                FALSE,
                INFINITE);
            if (result < WAIT_OBJECT_0 || result >= WAIT_OBJECT_0 + waitHandles.size())
            {
                break;
            }

            const HANDLE signaled = waitHandles[result - WAIT_OBJECT_0];
            if (stopEvent && signaled == stopEvent.get())
            {
                break;
            }
            if (showEvent && signaled == showEvent.get())
            {
                ResetEvent(showEvent.get());
                PostMessageW(appHwnd, ColorPickerUI::EditorWindow::WM_APP_ACTIVATE, 0, 0);
            }
            else if (terminateEvent && signaled == terminateEvent.get())
            {
                ResetEvent(terminateEvent.get());
                PostMessageW(appHwnd, ColorPickerUI::EditorWindow::WM_APP_EXIT, 0, 0);
                break;
            }
            else if (telemetryEvent && signaled == telemetryEvent.get())
            {
                ResetEvent(telemetryEvent.get());
            }
            else if (parentProcess && signaled == parentProcess.get())
            {
                Logger::info(L"Parent Runner process exited; shutting down ColorPickerUI.");
                PostMessageW(appHwnd, ColorPickerUI::EditorWindow::WM_APP_EXIT, 0, 0);
                break;
            }
        }
    });

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    // Guaranteed clean shutdown order.
    overlay->Stop();
    settingsWatcher.reset();

    if (stopEvent)
    {
        SetEvent(stopEvent.get());
    }
    if (ipcThread.joinable())
    {
        ipcThread.join();
    }

    editor.reset();
    overlay.reset();
    ColorPickerUI::PickerOverlay::EmergencyRestore();

    return static_cast<int>(msg.wParam);
}
