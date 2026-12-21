// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#include <array>

namespace PowerRenameUI
{
    struct PatternEntry
    {
        const char* code;
        const char* description;
    };

    inline constexpr std::array<PatternEntry, 16> kRegexCheatSheet = { {
        { ".", "Any character" },
        { "\\d", "Digit (0-9)" },
        { "\\D", "Non-digit character" },
        { "\\w", "Word character" },
        { "\\W", "Non-word character" },
        { "\\s", "Whitespace character" },
        { "\\S", "Non-whitespace character" },
        { "\\b", "Word boundary" },
        { "^", "Start of string" },
        { "$", "End of string" },
        { "*", "0 or more occurrences" },
        { "+", "1 or more occurrences" },
        { "?", "0 or 1 occurrence" },
        { "(abc)", "Capture group" },
        { "[abc]", "Character set" },
        { "a|b", "Alternation (or)" },
    } };

    inline constexpr std::array<PatternEntry, 24> kDateTimeCheatSheet = { {
        { "$YYYY", "Year (4 digits)" },
        { "$YY", "Year (2 digits)" },
        { "$Y", "Year (1 or 2 digits)" },
        { "$MMMM", "Month name (full)" },
        { "$MMM", "Month name (short)" },
        { "$MM", "Month (01-12)" },
        { "$M", "Month (1-12)" },
        { "$DDDD", "Day name (full)" },
        { "$DDD", "Day name (short)" },
        { "$DD", "Day of month (01-31)" },
        { "$D", "Day of month (1-31)" },
        { "$HH", "Hour 24h (00-23)" },
        { "$H", "Hour 24h (0-23)" },
        { "$TT", "AM/PM uppercase" },
        { "$tt", "am/pm lowercase" },
        { "$hh", "Hour 12h (01-12)" },
        { "$h", "Hour 12h (1-12)" },
        { "$mm", "Minutes (00-59)" },
        { "$m", "Minutes (0-59)" },
        { "$ss", "Seconds (00-59)" },
        { "$s", "Seconds (0-59)" },
        { "$fff", "Milliseconds (3 digits)" },
        { "$ff", "Milliseconds (2 digits)" },
        { "$f", "Milliseconds (1 digit)" },
    } };

    inline constexpr std::array<PatternEntry, 5> kCounterCheatSheet = { {
        { "${}", "Default counter (0, 1, 2...)" },
        { "${start=10}", "Counter starting at 10" },
        { "${increment=5}", "Counter stepping by 5" },
        { "${padding=8}", "Counter zero-padded to 8 digits" },
        { "${increment=3,padding=4,start=900}", "Combined counter options" },
    } };

    inline constexpr std::array<PatternEntry, 4> kRandomCheatSheet = { {
        { "${rstringalnum=9}", "Random alphanumeric (length 9)" },
        { "${rstringalpha=13}", "Random letters (length 13)" },
        { "${rstringdigit=36}", "Random digits (length 36)" },
        { "${ruuidv4}", "Random UUID v4" },
    } };
}
