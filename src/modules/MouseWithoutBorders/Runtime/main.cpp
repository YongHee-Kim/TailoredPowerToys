// PowerToys.MouseWithoutBorders.exe — native runtime for Mouse Without Borders.
// Usage: PowerToys.MouseWithoutBorders.exe [runner_pid]
// See docs/specs/mouse-without-borders-runtime.md §2. Service mode, drag & drop, screen capture,
// the original WinForms UI, DrawMouseEx and telemetry are deferred in Phase 5 (see Constants.h).

#include "pch.h"

#include "App.h"
#include "Constants.h"

#include <common/logger/logger.h>
#include <common/utils/logger_helper.h>

#include <exception>

namespace
{
    LONG WINAPI UnhandledFilter(EXCEPTION_POINTERS*)
    {
        // Never leave low-level hooks installed or input swallowed.
        mwbrt::App::EmergencyRestore();
        return EXCEPTION_CONTINUE_SEARCH;
    }

    void TerminateHandler()
    {
        mwbrt::App::EmergencyRestore();
        std::abort();
    }

    DWORD ParseRunnerPid()
    {
        int argc = 0;
        wil::unique_hlocal_ptr<LPWSTR> argv(CommandLineToArgvW(GetCommandLineW(), &argc));
        if (!argv || argc < 2)
        {
            return 0;
        }
        const LPWSTR* args = argv.get();
        const std::wstring_view arg(args[1]);
        DWORD pid = 0;
        for (const wchar_t c : arg)
        {
            if (c < L'0' || c > L'9')
            {
                return 0;
            }
            const uint64_t next = static_cast<uint64_t>(pid) * 10 + static_cast<uint64_t>(c - L'0');
            if (next > 0xFFFFFFFFull)
            {
                return 0;
            }
            pid = static_cast<DWORD>(next);
        }
        return pid;
    }
}

int WINAPI wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int)
{
    SetUnhandledExceptionFilter(UnhandledFilter);
    std::set_terminate(TerminateHandler);

    wil::unique_mutex_nothrow singleInstance(CreateMutexW(nullptr, TRUE, mwbrt::kSingleInstanceMutexName));
    if (!singleInstance || GetLastError() == ERROR_ALREADY_EXISTS)
    {
        return 0;
    }

    LoggerHelpers::init_logger(L"MouseWithoutBorders", L"Runtime", LogSettings::mouseWithoutBordersLoggerName);
    const DWORD runnerPid = ParseRunnerPid();
    Logger::info("MWB: runtime starting (runner pid {})", runnerPid);

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int exitCode = 0;
    try
    {
        exitCode = mwbrt::App::Instance().Run(hInstance, runnerPid);
    }
    catch (...)
    {
        mwbrt::App::EmergencyRestore();
        Logger::error("MWB: fatal exception");
        exitCode = 1;
    }
    if (SUCCEEDED(com))
    {
        CoUninitialize();
    }
    Logger::info("MWB: runtime exited ({})", exitCode);
    singleInstance.ReleaseMutex();
    return exitCode;
}
