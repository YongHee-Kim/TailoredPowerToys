#pragma once

#include "JsonDoc.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace SettingsGui
{
    struct HotkeyChord
    {
        bool win = false;
        bool ctrl = false;
        bool alt = false;
        bool shift = false;
        uint32_t code = 0;

        bool operator==(const HotkeyChord&) const noexcept = default;
    };

    struct HotkeyBindingEntry
    {
        size_t rowIndex = 0;
        std::wstring moduleKey;
        std::wstring moduleDisplayName;
        std::wstring actionLabel;
        HotkeyChord chord;
    };

    struct HotkeyConflict
    {
        size_t rowIndex = 0;
        std::vector<size_t> conflictingRowIndices;
    };

    bool IsModifierVk(uint32_t vk) noexcept;
    constexpr bool IsUnassigned(const HotkeyChord& chord) noexcept
    {
        return chord.code == 0U;
    }
    constexpr bool HasAnyModifier(const HotkeyChord& chord) noexcept
    {
        return chord.win || chord.ctrl || chord.alt || chord.shift;
    }
    constexpr bool IsFunctionKeyAllowedAlone(uint32_t vk) noexcept
    {
        return vk >= 0x7CU && vk <= 0x87U;
    }
    bool IsValidBinding(const HotkeyChord& chord) noexcept;

    std::string VkCodeToKeyName(uint32_t vk);  // As written in the settings files.
    std::string VkCodeToKeyLabel(uint32_t vk); // As shown on a keycap.
    std::vector<std::string> ToChips(const HotkeyChord& chord);
    std::string ToDisplayString(const HotkeyChord& chord); // Empty when unassigned.

    bool TryParseHotkeyFromJson(const JsonValue& node, HotkeyChord& outChord);
    JsonValue SerializeHotkeyToJson(const HotkeyChord& chord, bool wrappedInValue);

    std::vector<HotkeyConflict> FindInternalConflicts(std::span<const HotkeyBindingEntry> entries);
}
