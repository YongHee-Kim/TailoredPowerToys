// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "DisplayModels.h"
#include "DisplayToggleSettings.h"

#include <wil/resource.h>

#include <algorithm>
#include <format>

namespace DisplayToggleCore
{
    namespace
    {
        constexpr size_t kMaxStateFileBytes = 256;
        constexpr int kMaxDisplayConfigRetries = 4;

        std::string_view TrimAscii(std::string_view sv) noexcept
        {
            while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n'))
            {
                sv.remove_prefix(1);
            }
            while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n'))
            {
                sv.remove_suffix(1);
            }
            return sv;
        }

        std::wstring_view TrimAsciiW(std::wstring_view sv) noexcept
        {
            while (!sv.empty() && (sv.front() == L' ' || sv.front() == L'\t' || sv.front() == L'\r' || sv.front() == L'\n'))
            {
                sv.remove_prefix(1);
            }
            while (!sv.empty() && (sv.back() == L' ' || sv.back() == L'\t' || sv.back() == L'\r' || sv.back() == L'\n'))
            {
                sv.remove_suffix(1);
            }
            return sv;
        }

        bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept
        {
            if (a.size() != b.size())
            {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i)
            {
                const unsigned char ca = (a[i] >= 'A' && a[i] <= 'Z')
                    ? static_cast<unsigned char>(a[i] - 'A' + 'a')
                    : static_cast<unsigned char>(a[i]);
                const unsigned char cb = (b[i] >= 'A' && b[i] <= 'Z')
                    ? static_cast<unsigned char>(b[i] - 'A' + 'a')
                    : static_cast<unsigned char>(b[i]);
                if (ca != cb)
                {
                    return false;
                }
            }
            return true;
        }

        bool EqualsIgnoreCaseAsciiW(std::wstring_view a, std::wstring_view b) noexcept
        {
            if (a.size() != b.size())
            {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i)
            {
                const wchar_t ca = (a[i] >= L'A' && a[i] <= L'Z') ? static_cast<wchar_t>(a[i] - L'A' + L'a') : a[i];
                const wchar_t cb = (b[i] >= L'A' && b[i] <= L'Z') ? static_cast<wchar_t>(b[i] - L'A' + L'a') : b[i];
                if (ca != cb)
                {
                    return false;
                }
            }
            return true;
        }

        struct TargetKey
        {
            DWORD low = 0;
            LONG high = 0;
            UINT32 id = 0;

            bool operator==(const TargetKey&) const noexcept = default;
        };

        std::optional<std::string> ReadSmallFileUtf8(const std::filesystem::path& path)
        {
            if (path.empty())
            {
                return std::nullopt;
            }

            wil::unique_hfile file(CreateFileW(
                path.c_str(),
                GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr,
                OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL,
                nullptr));
            if (!file)
            {
                return std::nullopt;
            }

            LARGE_INTEGER fileSize{};
            if (!GetFileSizeEx(file.get(), &fileSize) || fileSize.QuadPart < 0 ||
                static_cast<uint64_t>(fileSize.QuadPart) > kMaxStateFileBytes)
            {
                return std::nullopt;
            }

            std::string buffer(static_cast<size_t>(fileSize.QuadPart), '\0');
            if (!buffer.empty())
            {
                DWORD bytesRead = 0;
                if (!ReadFile(file.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &bytesRead, nullptr))
                {
                    return std::nullopt;
                }
                buffer.resize(bytesRead);
            }
            return buffer;
        }
    }

    std::wstring_view ModeTitle(DisplayMode mode) noexcept
    {
        switch (mode)
        {
        case DisplayMode::PcScreen:
            return L"PC Screen";
        case DisplayMode::SecondScreen:
            return L"Second Screen";
        case DisplayMode::Extend:
            return L"Extend";
        case DisplayMode::Duplicate:
            return L"Duplicate";
        }
        return L"PC Screen";
    }

    std::string_view ModeStateValue(DisplayMode mode) noexcept
    {
        switch (mode)
        {
        case DisplayMode::PcScreen:
            return "internal";
        case DisplayMode::SecondScreen:
            return "external";
        case DisplayMode::Extend:
            return "extend";
        case DisplayMode::Duplicate:
            return "clone";
        }
        return "internal";
    }

    std::optional<DisplayMode> ModeFromStateValue(std::string_view value) noexcept
    {
        const auto trimmed = TrimAscii(value);
        if (EqualsIgnoreCaseAscii(trimmed, "internal"))
        {
            return DisplayMode::PcScreen;
        }
        if (EqualsIgnoreCaseAscii(trimmed, "external"))
        {
            return DisplayMode::SecondScreen;
        }
        if (EqualsIgnoreCaseAscii(trimmed, "extend"))
        {
            return DisplayMode::Extend;
        }
        if (EqualsIgnoreCaseAscii(trimmed, "clone"))
        {
            return DisplayMode::Duplicate;
        }
        return std::nullopt;
    }

    std::wstring_view ModeSwitchArg(DisplayMode mode) noexcept
    {
        switch (mode)
        {
        case DisplayMode::PcScreen:
            return L"/internal";
        case DisplayMode::SecondScreen:
            return L"/external";
        case DisplayMode::Extend:
            return L"/extend";
        case DisplayMode::Duplicate:
            return L"/clone";
        }
        return L"/internal";
    }

    std::optional<TogglePair> ParseTogglePair(std::wstring_view value) noexcept
    {
        const auto trimmed = TrimAsciiW(value);
        if (EqualsIgnoreCaseAsciiW(trimmed, L"1") ||
            EqualsIgnoreCaseAsciiW(trimmed, L"second") ||
            EqualsIgnoreCaseAsciiW(trimmed, L"external"))
        {
            return TogglePair::Second;
        }
        if (EqualsIgnoreCaseAsciiW(trimmed, L"2") ||
            EqualsIgnoreCaseAsciiW(trimmed, L"extend"))
        {
            return TogglePair::Extend;
        }
        if (EqualsIgnoreCaseAsciiW(trimmed, L"3") ||
            EqualsIgnoreCaseAsciiW(trimmed, L"duplicate") ||
            EqualsIgnoreCaseAsciiW(trimmed, L"clone"))
        {
            return TogglePair::Duplicate;
        }
        return std::nullopt;
    }

    std::optional<DisplayMode> ParsePreviewMode(std::wstring_view value) noexcept
    {
        const auto trimmed = TrimAsciiW(value);
        if (EqualsIgnoreCaseAsciiW(trimmed, L"pc") ||
            EqualsIgnoreCaseAsciiW(trimmed, L"internal"))
        {
            return DisplayMode::PcScreen;
        }
        if (EqualsIgnoreCaseAsciiW(trimmed, L"second") ||
            EqualsIgnoreCaseAsciiW(trimmed, L"external"))
        {
            return DisplayMode::SecondScreen;
        }
        if (EqualsIgnoreCaseAsciiW(trimmed, L"extend"))
        {
            return DisplayMode::Extend;
        }
        if (EqualsIgnoreCaseAsciiW(trimmed, L"duplicate") ||
            EqualsIgnoreCaseAsciiW(trimmed, L"clone"))
        {
            return DisplayMode::Duplicate;
        }
        return std::nullopt;
    }

    DisplayMode PartnerMode(TogglePair pair) noexcept
    {
        switch (pair)
        {
        case TogglePair::Second:
            return DisplayMode::SecondScreen;
        case TogglePair::Extend:
            return DisplayMode::Extend;
        case TogglePair::Duplicate:
            return DisplayMode::Duplicate;
        }
        return DisplayMode::SecondScreen;
    }

    DisplayMode ChooseTargetFromCurrent(TogglePair pair, DisplayMode current) noexcept
    {
        return (current == DisplayMode::PcScreen) ? PartnerMode(pair) : DisplayMode::PcScreen;
    }

    std::optional<DisplayMode> ClassifyMode(const DisplaySnapshot& snapshot) noexcept
    {
        if (snapshot.displays.empty())
        {
            return std::nullopt;
        }

        if (snapshot.topology.has_value())
        {
            return snapshot.topology;
        }

        bool hasInternal = false;
        bool hasExternal = false;
        for (const auto& display : snapshot.displays)
        {
            if (display.internal)
            {
                hasInternal = true;
            }
            else
            {
                hasExternal = true;
            }
        }

        if (hasInternal && !hasExternal)
        {
            return DisplayMode::PcScreen;
        }
        if (!hasInternal && hasExternal)
        {
            return DisplayMode::SecondScreen;
        }

        for (size_t i = 0; i < snapshot.displays.size(); ++i)
        {
            for (size_t j = i + 1; j < snapshot.displays.size(); ++j)
            {
                if (snapshot.displays[i].sourceLow == snapshot.displays[j].sourceLow &&
                    snapshot.displays[i].sourceHigh == snapshot.displays[j].sourceHigh &&
                    snapshot.displays[i].sourceId == snapshot.displays[j].sourceId)
                {
                    return DisplayMode::Duplicate;
                }
            }
        }

        return DisplayMode::Extend;
    }

    std::wstring_view Summary(const DisplaySnapshot& snapshot) noexcept
    {
        if (const auto mode = ClassifyMode(snapshot))
        {
            return ModeTitle(*mode);
        }
        return L"No Display";
    }

    std::wstring FormatMonitorNames(const DisplaySnapshot& snapshot)
    {
        std::wstring result;
        for (const auto& display : snapshot.displays)
        {
            const auto name = TrimAsciiW(display.name);
            if (name.empty())
            {
                continue;
            }
            if (!result.empty())
            {
                result.append(L", ");
            }
            result.append(name);
        }

        if (result.empty())
        {
            return L"No active monitor detected";
        }
        return result;
    }

    VerifyStateMachine::VerifyStateMachine(DisplayMode target, bool initialLaunchSucceeded) noexcept
        : m_target(target)
        , m_phase(initialLaunchSucceeded ? VerifyPhase::Switching : VerifyPhase::Failed)
    {
    }

    VerifyTickResult VerifyStateMachine::Tick(const std::optional<DisplaySnapshot>& snapshot, uint64_t elapsedMs)
    {
        if (m_phase != VerifyPhase::Switching)
        {
            return VerifyTickResult{ .phase = m_phase };
        }

        if (snapshot.has_value())
        {
            m_latestSnapshot = snapshot;
        }

        const std::optional<DisplayMode> currentMode = m_latestSnapshot.has_value()
            ? ClassifyMode(*m_latestSnapshot)
            : std::nullopt;

        if (currentMode.has_value() && *currentMode == m_target)
        {
            ++m_matchStreak;
            if (m_matchStreak >= kStablePollsRequired)
            {
                m_phase = VerifyPhase::Succeeded;
                return VerifyTickResult{
                    .phase = VerifyPhase::Succeeded,
                    .shouldRetrySwitch = false,
                    .shouldRecordMode = true,
                    .modeToRecord = m_target,
                    .shouldPlaySuccessSound = true,
                    .shouldPlayFailureSound = false,
                    .stopTimer = true
                };
            }
            return VerifyTickResult{ .phase = VerifyPhase::Switching };
        }

        m_matchStreak = 0;

        if (elapsedMs >= kGiveUpMs)
        {
            m_phase = VerifyPhase::Failed;
            VerifyTickResult result;
            result.phase = VerifyPhase::Failed;
            if (currentMode.has_value())
            {
                result.shouldRecordMode = true;
                result.modeToRecord = *currentMode;
            }
            result.shouldPlayFailureSound = true;
            result.stopTimer = true;
            return result;
        }

        if (m_retries < kRetryAtMs.size() && elapsedMs >= kRetryAtMs[m_retries])
        {
            ++m_retries;
            return VerifyTickResult{
                .phase = VerifyPhase::Switching,
                .shouldRetrySwitch = true
            };
        }

        return VerifyTickResult{ .phase = VerifyPhase::Switching };
    }

    bool IsInternalOutputTech(DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY tech) noexcept
    {
        switch (tech)
        {
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL:
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED:
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED:
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS:
            return true;
        default:
            return false;
        }
    }

    std::optional<DisplayMode> QueryCurrentTopology()
    {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths;
        std::vector<DISPLAYCONFIG_MODE_INFO> modes;
        DISPLAYCONFIG_TOPOLOGY_ID topologyId{};

        LONG status = ERROR_INSUFFICIENT_BUFFER;
        for (int attempt = 0; attempt < kMaxDisplayConfigRetries && status == ERROR_INSUFFICIENT_BUFFER; ++attempt)
        {
            UINT32 pathCount = 0;
            UINT32 modeCount = 0;
            status = GetDisplayConfigBufferSizes(QDC_DATABASE_CURRENT, &pathCount, &modeCount);
            if (status != ERROR_SUCCESS)
            {
                return std::nullopt;
            }
            paths.resize(pathCount);
            modes.resize(modeCount);
            status = QueryDisplayConfig(QDC_DATABASE_CURRENT, &pathCount, paths.data(), &modeCount, modes.data(), &topologyId);
        }

        if (status != ERROR_SUCCESS)
        {
            return std::nullopt;
        }

        switch (topologyId)
        {
        case DISPLAYCONFIG_TOPOLOGY_INTERNAL:
            return DisplayMode::PcScreen;
        case DISPLAYCONFIG_TOPOLOGY_EXTERNAL:
            return DisplayMode::SecondScreen;
        case DISPLAYCONFIG_TOPOLOGY_EXTEND:
            return DisplayMode::Extend;
        case DISPLAYCONFIG_TOPOLOGY_CLONE:
            return DisplayMode::Duplicate;
        default:
            return std::nullopt;
        }
    }

    std::optional<DisplaySnapshot> QueryDisplaySnapshot()
    {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths;
        std::vector<DISPLAYCONFIG_MODE_INFO> modes;

        LONG status = ERROR_INSUFFICIENT_BUFFER;
        for (int attempt = 0; attempt < kMaxDisplayConfigRetries && status == ERROR_INSUFFICIENT_BUFFER; ++attempt)
        {
            UINT32 pathCount = 0;
            UINT32 modeCount = 0;
            status = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount);
            if (status != ERROR_SUCCESS)
            {
                return std::nullopt;
            }

            if (pathCount == 0)
            {
                return DisplaySnapshot{};
            }

            paths.resize(pathCount);
            modes.resize(modeCount);
            status = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr);
            if (status == ERROR_SUCCESS)
            {
                paths.resize(pathCount);
                modes.resize(modeCount);
            }
        }

        if (status != ERROR_SUCCESS)
        {
            return std::nullopt;
        }

        DisplaySnapshot snapshot;
        std::vector<TargetKey> seenTargets;
        snapshot.displays.reserve(paths.size());
        seenTargets.reserve(paths.size());

        for (const auto& path : paths)
        {
            const TargetKey key{
                path.targetInfo.adapterId.LowPart,
                path.targetInfo.adapterId.HighPart,
                path.targetInfo.id
            };
            if (std::find(seenTargets.begin(), seenTargets.end(), key) != seenTargets.end())
            {
                continue;
            }
            seenTargets.push_back(key);

            const bool isInternal = IsInternalOutputTech(path.targetInfo.outputTechnology);
            std::wstring name;

            DISPLAYCONFIG_TARGET_DEVICE_NAME targetName{};
            targetName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
            targetName.header.size = sizeof(targetName);
            targetName.header.adapterId = path.targetInfo.adapterId;
            targetName.header.id = path.targetInfo.id;
            if (DisplayConfigGetDeviceInfo(&targetName.header) == ERROR_SUCCESS)
            {
                const auto friendly = TrimAsciiW(targetName.monitorFriendlyDeviceName);
                if (!friendly.empty())
                {
                    name.assign(friendly);
                }
            }

            if (name.empty())
            {
                name = isInternal ? L"Built-in Display" : L"External Display";
            }

            snapshot.displays.push_back(ActiveDisplay{
                .name = std::move(name),
                .internal = isInternal,
                .sourceLow = path.sourceInfo.adapterId.LowPart,
                .sourceHigh = path.sourceInfo.adapterId.HighPart,
                .sourceId = path.sourceInfo.id
            });
        }

        snapshot.topology = QueryCurrentTopology();
        return snapshot;
    }

    std::filesystem::path GetStateFilePath()
    {
        wchar_t tempPath[MAX_PATH + 1]{};
        const DWORD len = GetTempPathW(static_cast<DWORD>(std::size(tempPath)), tempPath);
        if (len == 0 || len >= std::size(tempPath))
        {
            return {};
        }
        return std::filesystem::path(tempPath) / L"display_mode.txt";
    }

    std::optional<DisplayMode> ReadConfirmedMode(const std::filesystem::path& path)
    {
        const auto content = ReadSmallFileUtf8(path);
        if (!content.has_value())
        {
            return std::nullopt;
        }
        return ModeFromStateValue(*content);
    }

    bool RecordConfirmedMode(DisplayMode mode, const std::filesystem::path& path)
    {
        if (path.empty())
        {
            return false;
        }
        return WriteFileAtomically(path, ModeStateValue(mode));
    }

    DisplayMode ChooseTargetMode(TogglePair pair)
    {
        if (const auto snapshot = QueryDisplaySnapshot())
        {
            if (const auto current = ClassifyMode(*snapshot))
            {
                return ChooseTargetFromCurrent(pair, *current);
            }
        }

        if (const auto recorded = ReadConfirmedMode())
        {
            return ChooseTargetFromCurrent(pair, *recorded);
        }

        return PartnerMode(pair);
    }

    bool LaunchDisplaySwitch(DisplayMode target)
    {
        wchar_t systemDir[MAX_PATH + 1]{};
        const UINT len = GetSystemDirectoryW(systemDir, static_cast<UINT>(std::size(systemDir)));
        if (len == 0 || len >= std::size(systemDir))
        {
            return false;
        }

        const std::filesystem::path exePath = std::filesystem::path(systemDir) / L"DisplaySwitch.exe";
        std::wstring commandLine = std::format(L"\"{}\" {}", exePath.wstring(), ModeSwitchArg(target));

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};

        if (!CreateProcessW(
                exePath.c_str(),
                commandLine.data(),
                nullptr,
                nullptr,
                FALSE,
                CREATE_NO_WINDOW,
                nullptr,
                nullptr,
                &si,
                &pi))
        {
            return false;
        }

        if (pi.hThread != nullptr)
        {
            CloseHandle(pi.hThread);
        }
        if (pi.hProcess != nullptr)
        {
            CloseHandle(pi.hProcess);
        }
        return true;
    }
}
