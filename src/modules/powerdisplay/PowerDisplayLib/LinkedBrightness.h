// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#include "DisplayModels.h"
#include <string>
#include <utility>
#include <vector>

namespace PowerDisplayCore
{
    // Computes delta from source monitor's current brightness percent and applies it to all other
    // controllable, non-excluded monitors, clamping each target percent to [0, 100].
    std::vector<std::pair<std::wstring, int>> PlanLinkedBrightness(
        const std::vector<MonitorState>& monitors,
        const std::vector<std::wstring>& excludedIds,
        const std::wstring& sourceId,
        int newSourcePercent);

    // Accumulates signed Windows WHEEL_DELTA (120) notches and emits brightness percent deltas
    // (completed notches * increment, with increment clamped to [1, 25]).
    class WheelDeltaAccumulator
    {
    public:
        explicit WheelDeltaAccumulator(int increment = 5) noexcept;

        void SetIncrement(int increment) noexcept;
        int GetIncrement() const noexcept;
        int GetPendingDelta() const noexcept;
        void Reset() noexcept;

        int AddDelta(int wheelDelta) noexcept;

    private:
        int m_increment = 5;
        int m_accumulator = 0;
    };
}
