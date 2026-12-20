// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace PowerDisplayCore
{
    struct WmiBrightnessInfo
    {
        std::wstring instanceName;
        uint8_t currentBrightness = 0;
        std::vector<uint8_t> levels;
    };

    class WmiController
    {
    public:
        static std::vector<WmiBrightnessInfo> QueryBrightness();
        static std::optional<uint8_t> GetBrightness(const std::wstring& instanceName = L"");
        static bool SetBrightness(uint8_t level, const std::wstring& instanceName = L"");
    };
}
