#include "pch.h"
#include "AwakeApp.h"
#include "AwakeLogic.h"

#include <common/SettingsAPI/settings_helpers.h>
#include <common/logger/logger.h>
#include <common/utils/process_path.h>

namespace
{
    constexpr const wchar_t* kInstanceMutexName = L"Local\\PowerToys_Awake_InstanceMutex";

    struct LocalFreeDeleter
    {
        void operator()(wchar_t** ptr) const noexcept
        {
            if (ptr != nullptr)
            {
                LocalFree(ptr);
            }
        }
    };
}

int APIENTRY wWinMain(
    _In_ HINSTANCE hInstance,
    _In_opt_ HINSTANCE /*hPrevInstance*/,
    _In_ LPWSTR /*lpCmdLine*/,
    _In_ int /*nCmdShow*/)
{
    wil::unique_handle instanceMutex(CreateMutexW(nullptr, TRUE, kInstanceMutexName));
    if (!instanceMutex)
    {
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        return 0;
    }

    const std::wstring exeDir = get_module_folderpath(nullptr);
    if (!exeDir.empty())
    {
        SetCurrentDirectoryW(exeDir.c_str());
    }

    std::filesystem::path logFilePath(PTSettingsHelper::get_module_save_folder_location(L"Awake"));
    logFilePath.append(LogSettings::awakeLogPath);
    Logger::init("awake", logFilePath.wstring(), PTSettingsHelper::get_log_settings_file_location());

    int argc = 0;
    std::unique_ptr<wchar_t*[], LocalFreeDeleter> argv(CommandLineToArgvW(GetCommandLineW(), &argc));
    if (!argv)
    {
        Logger::error("CommandLineToArgvW failed.");
        return 1;
    }

    AwakeLogic::AwakeCliOptions cliOptions = AwakeLogic::ParseCommandLine(argc, argv.get());
    if (cliOptions.parseError)
    {
        Logger::error(L"Invalid command line: {}", cliOptions.errorMessage);
        return 1;
    }

    AwakeApp app(hInstance, std::move(cliOptions), exeDir);
    const int exitCode = app.Run();
    Logger::info("PowerToys Awake exiting with code {}.", exitCode);
    Logger::flush();
    return exitCode;
}
