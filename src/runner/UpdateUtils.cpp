#include "pch.h"

#include "UpdateUtils.h"

#include <common/logger/logger.h>
#include <common/utils/process_path.h>

SHELLEXECUTEINFOW LaunchPowerToysUpdate(const wchar_t* cmdline)
{
    std::wstring powertoysUpdaterPath;
    powertoysUpdaterPath = get_module_folderpath();

    powertoysUpdaterPath += L"\\PowerToys.Update.exe";
    SHELLEXECUTEINFOW sei{ sizeof(sei) };
    sei.fMask = { SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC | SEE_MASK_NOCLOSEPROCESS };
    sei.lpFile = powertoysUpdaterPath.c_str();
    sei.nShow = SW_SHOWNORMAL;
    sei.lpParameters = cmdline;
    ShellExecuteExW(&sei);
    return sei;
}

void PeriodicUpdateWorker()
{
    Logger::info("Legacy upstream runner update worker is disabled in Tailored PowerToys");
}

void CheckForUpdatesCallback()
{
    Logger::info("Legacy upstream runner update check is disabled; use Settings UI -> About -> Update");
}
