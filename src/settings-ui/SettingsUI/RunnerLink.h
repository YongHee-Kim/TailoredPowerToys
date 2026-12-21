#pragma once

#include <windows.h>
#include <string_view>

namespace SettingsGui::RunnerLink
{
    inline constexpr ULONG_PTR kCopyDataMagic = 0x54505431ULL;
    inline constexpr size_t kMaxCopyDataBytes = 1024U * 1024U;

    HWND FindRunnerWindow() noexcept;
    bool SendReloadSettingsCommand() noexcept;
    bool SendClosePowerToysCommand() noexcept;
    bool SendCopyDataJson(HWND senderHwnd, std::string_view utf8Json) noexcept;
}
