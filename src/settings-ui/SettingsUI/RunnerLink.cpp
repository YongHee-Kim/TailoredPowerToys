#include "pch.h"

#include "RunnerLink.h"
#include "JsonDoc.h"
#include "SettingsModel.h"

#include <common/logger/logger.h>

namespace SettingsGui::RunnerLink
{
    HWND FindRunnerWindow() noexcept
    {
        return FindWindowW(kRunnerTrayWindowClassName, nullptr);
    }

    bool SendReloadSettingsCommand() noexcept
    {
        HWND trayHwnd = FindRunnerWindow();
        if (trayHwnd == nullptr)
        {
            return false;
        }
        return PostMessageW(trayHwnd, WM_COMMAND, kRunnerCmdReloadSettings, 0) != FALSE;
    }

    bool SendClosePowerToysCommand() noexcept
    {
        HWND trayHwnd = FindRunnerWindow();
        if (trayHwnd == nullptr)
        {
            return false;
        }
        return PostMessageW(trayHwnd, WM_COMMAND, kRunnerCmdClosePowerToys, 0) != FALSE;
    }

    bool SendCopyDataJson(HWND senderHwnd, std::string_view utf8Json) noexcept
    {
        HWND trayHwnd = FindRunnerWindow();
        if (trayHwnd == nullptr || utf8Json.empty())
        {
            return false;
        }

        try
        {
            std::wstring wideJson = Utf8ToWide(utf8Json);
            if (wideJson.empty() || wideJson.find(L'\0') != std::wstring::npos)
            {
                return false;
            }

            const size_t byteLen = (wideJson.size() + 1U) * sizeof(wchar_t);
            if (byteLen == 0 || byteLen > kMaxCopyDataBytes)
            {
                Logger::warn(L"Skipping Runner WM_COPYDATA payload exceeding 1 MiB ({} bytes)", byteLen);
                return false;
            }

            COPYDATASTRUCT cds{};
            cds.dwData = kCopyDataMagic;
            cds.cbData = static_cast<DWORD>(byteLen);
            cds.lpData = wideJson.data();

            DWORD_PTR result = 0;
            const LRESULT ok = SendMessageTimeoutW(
                trayHwnd,
                WM_COPYDATA,
                reinterpret_cast<WPARAM>(senderHwnd),
                reinterpret_cast<LPARAM>(&cds),
                SMTO_ABORTIFHUNG,
                2000,
                &result);
            if (ok == 0)
            {
                Logger::warn(L"SendMessageTimeoutW WM_COPYDATA failed: {}", GetLastError());
                return false;
            }
            return true;
        }
        catch (...)
        {
            return false;
        }
    }
}
