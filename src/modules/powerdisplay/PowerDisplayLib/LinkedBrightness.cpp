// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "LinkedBrightness.h"
#include "VcpCodes.h"

#include <Windows.h>
#include <algorithm>
#include <cstdint>

namespace PowerDisplayCore
{
    namespace
    {
        bool EqualsIgnoreCase(std::wstring_view lhs, std::wstring_view rhs) noexcept
        {
            if (lhs.size() != rhs.size())
            {
                return false;
            }
            return _wcsnicmp(lhs.data(), rhs.data(), lhs.size()) == 0;
        }

        bool IsExcluded(const std::vector<std::wstring>& excludedIds, std::wstring_view monitorId) noexcept
        {
            for (const auto& excluded : excludedIds)
            {
                if (EqualsIgnoreCase(excluded, monitorId))
                {
                    return true;
                }
            }
            return false;
        }
    }

    std::vector<std::pair<std::wstring, int>> PlanLinkedBrightness(
        const std::vector<MonitorState>& monitors,
        const std::vector<std::wstring>& excludedIds,
        const std::wstring& sourceId,
        int newSourcePercent)
    {
        std::vector<std::pair<std::wstring, int>> plan;
        if (sourceId.empty() || IsExcluded(excludedIds, sourceId))
        {
            return plan;
        }

        const MonitorState* source = nullptr;
        for (const auto& monitor : monitors)
        {
            if (EqualsIgnoreCase(monitor.id, sourceId))
            {
                source = &monitor;
                break;
            }
        }

        if (source == nullptr || source->backend == MonitorBackend::Unknown || !source->brightness.supported)
        {
            return plan;
        }

        const int clampedSource = std::clamp(newSourcePercent, 0, 100);
        const int sourceCurrent = NormalizeToPercent(source->brightness.currentValue, source->brightness.maxValue);
        const int delta = clampedSource - sourceCurrent;

        for (const auto& monitor : monitors)
        {
            if (EqualsIgnoreCase(monitor.id, sourceId))
            {
                continue;
            }
            if (monitor.backend == MonitorBackend::Unknown || !monitor.brightness.supported)
            {
                continue;
            }
            if (IsExcluded(excludedIds, monitor.id))
            {
                continue;
            }

            const int current = NormalizeToPercent(monitor.brightness.currentValue, monitor.brightness.maxValue);
            const int target = std::clamp(current + delta, 0, 100);
            plan.emplace_back(monitor.id, target);
        }

        return plan;
    }

    WheelDeltaAccumulator::WheelDeltaAccumulator(int increment) noexcept
        : m_increment(std::clamp(increment, 1, 25))
    {
    }

    void WheelDeltaAccumulator::SetIncrement(int increment) noexcept
    {
        m_increment = std::clamp(increment, 1, 25);
    }

    int WheelDeltaAccumulator::GetIncrement() const noexcept
    {
        return m_increment;
    }

    int WheelDeltaAccumulator::GetPendingDelta() const noexcept
    {
        return m_accumulator;
    }

    void WheelDeltaAccumulator::Reset() noexcept
    {
        m_accumulator = 0;
    }

    int WheelDeltaAccumulator::AddDelta(int wheelDelta) noexcept
    {
        const int64_t total = static_cast<int64_t>(m_accumulator) + static_cast<int64_t>(wheelDelta);
        const int64_t notches = total / static_cast<int64_t>(WHEEL_DELTA);
        m_accumulator = static_cast<int>(total - notches * static_cast<int64_t>(WHEEL_DELTA));
        const int64_t stepPercent = notches * static_cast<int64_t>(m_increment);
        return static_cast<int>(stepPercent);
    }
}
