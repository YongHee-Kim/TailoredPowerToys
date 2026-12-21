#include "pch.h"

#include "App.h"
#include "SettingsModel.h"

#include <common/Display/dpi_aware.h>
#include <common/utils/logger_helper.h>

namespace
{
    constexpr wchar_t kSingleInstanceMutexName[] = L"Local\\PowerToys_SettingsUI_InstanceMutex";
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, PWSTR /*pCmdLine*/, int nCmdShow)
{
    DPIAware::EnableDPIAwarenessForThisProcess();

    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool comInitialized = SUCCEEDED(comHr);

    LoggerHelpers::init_logger(L"SettingsUI", L"SettingsUI", "SettingsUI");

    int exitCode = 0;
    {
        // Single-instance guard: focus existing Settings window if already running.
        wil::unique_mutex_nothrow singleInstanceMutex(CreateMutexW(nullptr, TRUE, kSingleInstanceMutexName));
        if (!singleInstanceMutex || GetLastError() == ERROR_ALREADY_EXISTS)
        {
            if (HWND existing = FindWindowW(SettingsGui::kSettingsWindowClassName, nullptr); existing != nullptr)
            {
                if (IsIconic(existing))
                {
                    ShowWindow(existing, SW_RESTORE);
                }
                SetForegroundWindow(existing);
            }
            exitCode = 0;
        }
        else
        {
            exitCode = SettingsGui::App::Run(hInstance, nCmdShow);
        }
    }

    if (comInitialized)
    {
        CoUninitialize();
    }

    return exitCode;
}
