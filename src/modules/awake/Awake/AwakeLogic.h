#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace AwakeLogic
{
    enum class AwakeMode : int
    {
        PASSIVE = 0,
        INDEFINITE = 1,
        TIMED = 2,
        EXPIRABLE = 3
    };

    int64_t GetCurrentUnixSeconds() noexcept;
    std::wstring FormatUnixSecondsToIso8601Utc(int64_t unixSeconds);
    std::optional<int64_t> ParseIso8601ToUnixSeconds(std::wstring_view text) noexcept;
    int64_t ComputeRemainingSeconds(int64_t expirationUnixSeconds, int64_t nowUnixSeconds) noexcept;
    constexpr uint32_t ComputeTimedSeconds(uint32_t intervalHours, uint32_t intervalMinutes) noexcept
    {
        constexpr uint64_t kMaxSeconds = std::numeric_limits<uint32_t>::max();
        const uint64_t total =
            static_cast<uint64_t>(intervalHours) * 3600ULL +
            static_cast<uint64_t>(intervalMinutes) * 60ULL;
        return static_cast<uint32_t>(std::min(total, kMaxSeconds));
    }
    std::wstring FormatRemainingDuration(int64_t remainingSeconds);

    struct AwakeSettings
    {
        bool keepDisplayOn = false;
        bool allowDisplayOffWhileLocked = true;
        AwakeMode mode = AwakeMode::PASSIVE;
        uint32_t intervalHours = 0;
        uint32_t intervalMinutes = 1;
        std::wstring expirationDateTime = FormatUnixSecondsToIso8601Utc(GetCurrentUnixSeconds());
        std::vector<std::pair<std::wstring, uint32_t>> customTrayTimes;
    };

    EXECUTION_STATE ComputeAwakeState(
        AwakeMode mode,
        bool keepDisplayOn,
        bool isScreenLocked,
        bool allowDisplayOffWhileLocked) noexcept;

    AwakeSettings ParseAwakeSettingsJson(const std::wstring& jsonText);
    std::wstring SerializeAwakeSettingsJson(const AwakeSettings& settings);

    std::vector<std::pair<std::wstring, uint32_t>> GetEffectiveTrayTimes(const AwakeSettings& settings);

    struct AwakeCliOptions
    {
        bool usePtConfig = false;
        DWORD pid = 0;
        bool displayOn = false;
        uint32_t timeLimitSeconds = 0;
        std::wstring expireAt;
        bool parseError = false;
        std::wstring errorMessage;
    };

    AwakeCliOptions ParseCommandLine(int argc, const wchar_t* const* argv);
}
