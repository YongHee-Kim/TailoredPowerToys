// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace DisplayToggleCore
{
    enum class DisplayMode : uint8_t
    {
        PcScreen,
        SecondScreen,
        Extend,
        Duplicate
    };

    enum class TogglePair : uint8_t
    {
        Second = 1,
        Extend = 2,
        Duplicate = 3
    };

    struct ActiveDisplay
    {
        std::wstring name;
        bool internal = false;
        uint32_t sourceLow = 0;
        int32_t sourceHigh = 0;
        uint32_t sourceId = 0;
    };

    struct DisplaySnapshot
    {
        std::vector<ActiveDisplay> displays;
        // Windows' own topology (what Win+P reports). Preferred over guessing from
        // output technology, which fails on desktops with no built-in panel.
        std::optional<DisplayMode> topology;
    };

    std::wstring_view ModeTitle(DisplayMode mode) noexcept;
    std::string_view ModeStateValue(DisplayMode mode) noexcept;
    std::optional<DisplayMode> ModeFromStateValue(std::string_view value) noexcept;
    std::wstring_view ModeSwitchArg(DisplayMode mode) noexcept;

    std::optional<TogglePair> ParseTogglePair(std::wstring_view value) noexcept;
    std::optional<DisplayMode> ParsePreviewMode(std::wstring_view value) noexcept;
    DisplayMode PartnerMode(TogglePair pair) noexcept;
    DisplayMode ChooseTargetFromCurrent(TogglePair pair, DisplayMode current) noexcept;

    std::optional<DisplayMode> ClassifyMode(const DisplaySnapshot& snapshot) noexcept;
    std::wstring_view Summary(const DisplaySnapshot& snapshot) noexcept;
    std::wstring FormatMonitorNames(const DisplaySnapshot& snapshot);

    inline constexpr uint32_t kVerifyIntervalMs = 300;
    inline constexpr uint32_t kStablePollsRequired = 2;
    inline constexpr std::array<uint64_t, 2> kRetryAtMs = { 3000, 6500 };
    inline constexpr uint64_t kGiveUpMs = 10000;

    enum class VerifyPhase : uint8_t
    {
        Switching,
        Succeeded,
        Failed
    };

    struct VerifyTickResult
    {
        VerifyPhase phase = VerifyPhase::Switching;
        bool shouldRetrySwitch = false;
        bool shouldRecordMode = false;
        std::optional<DisplayMode> modeToRecord;
        bool shouldPlaySuccessSound = false;
        bool shouldPlayFailureSound = false;
        bool stopTimer = false;
    };

    class VerifyStateMachine
    {
    public:
        VerifyStateMachine(DisplayMode target, bool initialLaunchSucceeded) noexcept;

        VerifyTickResult Tick(const std::optional<DisplaySnapshot>& snapshot, uint64_t elapsedMs);

        DisplayMode Target() const noexcept { return m_target; }
        VerifyPhase Phase() const noexcept { return m_phase; }
        const std::optional<DisplaySnapshot>& LatestSnapshot() const noexcept { return m_latestSnapshot; }
        uint32_t MatchStreak() const noexcept { return m_matchStreak; }
        uint32_t Retries() const noexcept { return m_retries; }

    private:
        DisplayMode m_target;
        VerifyPhase m_phase;
        std::optional<DisplaySnapshot> m_latestSnapshot;
        uint32_t m_matchStreak = 0;
        uint32_t m_retries = 0;
    };

    bool IsInternalOutputTech(DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY tech) noexcept;
    std::optional<DisplaySnapshot> QueryDisplaySnapshot();

    std::filesystem::path GetStateFilePath();
    std::optional<DisplayMode> ReadConfirmedMode(const std::filesystem::path& path = GetStateFilePath());
    bool RecordConfirmedMode(DisplayMode mode, const std::filesystem::path& path = GetStateFilePath());

    std::optional<DisplayMode> QueryCurrentTopology();
    DisplayMode ChooseTargetMode(TogglePair pair);
    bool LaunchDisplaySwitch(DisplayMode target);
}
