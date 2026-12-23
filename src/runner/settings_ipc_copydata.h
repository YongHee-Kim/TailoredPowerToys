// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#include <Windows.h>
#include <string>
#include <string_view>

namespace SettingsIpcCopyData
{
    inline constexpr ULONG_PTR kMagic = 0x54505431ULL; // 'TPT1'
    inline constexpr DWORD kMaxBytes = 1024U * 1024U;  // 1 MiB
    inline constexpr wchar_t kAllowedExeName[] = L"PowerToys.Settings.exe";
    inline constexpr wchar_t kAllowedMwbExeName[] = L"PowerToys.MouseWithoutBorders.exe";

    bool IsAllowedSenderImagePath(std::wstring_view senderImagePath, std::wstring_view runnerDirectory) noexcept;
    bool TryExtractCopyDataPayload(const COPYDATASTRUCT* cds, std::wstring& outPayload) noexcept;
    bool IsAuthorizedSettingsSender(HWND senderHwnd, const std::wstring& runnerDirectory) noexcept;
}
