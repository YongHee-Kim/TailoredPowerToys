// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#include <cstdint>
#include <map>
#include <string_view>
#include <vector>

namespace PowerDisplayCore
{
    struct ParsedCapabilities
    {
        std::vector<uint8_t> codes;
        std::map<uint8_t, std::vector<uint32_t>> discreteValues;

        bool Supports(uint8_t code) const noexcept;
    };

    ParsedCapabilities ParseMccsCapabilities(std::string_view capabilities);
    ParsedCapabilities ParseMccsCapabilities(std::wstring_view capabilities);
}
