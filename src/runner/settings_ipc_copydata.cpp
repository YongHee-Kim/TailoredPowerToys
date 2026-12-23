// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "pch.h"
#include "settings_ipc_copydata.h"

#include <algorithm>
#include <cstring>
#include <cwchar>
#include <filesystem>

#include <wil/resource.h>

namespace SettingsIpcCopyData
{
    namespace
    {
        std::wstring normalize_path(std::wstring_view rawPath, bool trimTrailingBackslashes)
        {
            if (rawPath.empty() || rawPath.find(L'\0') != std::wstring_view::npos)
            {
                return {};
            }

            std::wstring withBackslashes{ rawPath };
            std::replace(withBackslashes.begin(), withBackslashes.end(), L'/', L'\\');

            const std::filesystem::path normalizedPath = std::filesystem::path{ withBackslashes }.lexically_normal();
            if (!normalizedPath.is_absolute())
            {
                return {};
            }

            std::wstring normalized = normalizedPath.wstring();
            if (trimTrailingBackslashes)
            {
                const std::wstring root = normalizedPath.root_path().wstring();
                while (normalized.size() > root.size() && normalized.back() == L'\\')
                {
                    normalized.pop_back();
                }
            }

            return normalized;
        }
    }

    bool IsAllowedSenderImagePath(std::wstring_view senderImagePath, std::wstring_view runnerDirectory) noexcept
    {
        try
        {
            const std::wstring normalizedRunnerDir = normalize_path(runnerDirectory, true);
            const std::wstring normalizedSenderPath = normalize_path(senderImagePath, false);
            if (normalizedRunnerDir.empty() || normalizedSenderPath.empty())
            {
                return false;
            }

            const auto matchesAllowed = [&](std::wstring_view exeName) {
                const std::wstring expectedSenderPath = (std::filesystem::path{ normalizedRunnerDir } / exeName).lexically_normal().wstring();
                return _wcsicmp(normalizedSenderPath.c_str(), expectedSenderPath.c_str()) == 0;
            };
            return matchesAllowed(kAllowedExeName) || matchesAllowed(kAllowedMwbExeName);
        }
        catch (...)
        {
            return false;
        }
    }

    bool TryExtractCopyDataPayload(const COPYDATASTRUCT* cds, std::wstring& outPayload) noexcept
    {
        outPayload.clear();

        if (cds == nullptr ||
            cds->dwData != kMagic ||
            cds->lpData == nullptr ||
            cds->cbData == 0 ||
            cds->cbData > kMaxBytes ||
            (cds->cbData % sizeof(wchar_t)) != 0)
        {
            return false;
        }

        try
        {
            const size_t charCount = cds->cbData / sizeof(wchar_t);
            std::wstring payload(charCount, L'\0');
            std::memcpy(payload.data(), cds->lpData, cds->cbData);

            if (!payload.empty() && payload.back() == L'\0')
            {
                payload.pop_back();
            }

            if (payload.empty() || payload.find(L'\0') != std::wstring::npos)
            {
                return false;
            }

            outPayload = std::move(payload);
            return true;
        }
        catch (...)
        {
            outPayload.clear();
            return false;
        }
    }

    bool IsAuthorizedSettingsSender(HWND senderHwnd, const std::wstring& runnerDirectory) noexcept
    {
        if (senderHwnd == nullptr)
        {
            return false;
        }

        try
        {
            DWORD senderPid = 0;
            GetWindowThreadProcessId(senderHwnd, &senderPid);
            if (senderPid == 0)
            {
                return false;
            }

            wil::unique_handle process{ OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, senderPid) };
            if (!process)
            {
                return false;
            }

            std::wstring imagePath(MAX_PATH, L'\0');
            for (;;)
            {
                DWORD size = static_cast<DWORD>(imagePath.size());
                if (QueryFullProcessImageNameW(process.get(), 0, imagePath.data(), &size))
                {
                    imagePath.resize(size);
                    break;
                }

                if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || imagePath.size() >= 32768)
                {
                    return false;
                }

                imagePath.resize(imagePath.size() * 2);
            }

            return IsAllowedSenderImagePath(imagePath, runnerDirectory);
        }
        catch (...)
        {
            return false;
        }
    }
}
