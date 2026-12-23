#include "Hotkey.h"

namespace SettingsGui
{
    namespace
    {
        constexpr uint32_t kVkShift = 0x10U;
        constexpr uint32_t kVkControl = 0x11U;
        constexpr uint32_t kVkMenu = 0x12U;
        constexpr uint32_t kVkLWin = 0x5BU;
        constexpr uint32_t kVkRWin = 0x5CU;
        constexpr uint32_t kVkLShift = 0xA0U;
        constexpr uint32_t kVkRShift = 0xA1U;
        constexpr uint32_t kVkLControl = 0xA2U;
        constexpr uint32_t kVkRControl = 0xA3U;
        constexpr uint32_t kVkLMenu = 0xA4U;
        constexpr uint32_t kVkRMenu = 0xA5U;

        constexpr uint32_t kVkNumpad0 = 0x60U;
        constexpr uint32_t kVkNumpad9 = 0x69U;
        constexpr uint32_t kVkF1 = 0x70U;
        constexpr uint32_t kVkF24 = 0x87U;

        bool TryReadOptionalBool(const JsonValue& obj, std::string_view key, bool& outValue) noexcept
        {
            const JsonValue* field = obj.FindObjectField(key);
            if (field == nullptr)
            {
                outValue = false;
                return true;
            }
            return field->TryGetBool(outValue);
        }

        std::string FormatUpperHex(uint32_t vk)
        {
            static constexpr char kHexDigits[] = "0123456789ABCDEF";
            if (vk <= 0xFFU)
            {
                std::string result = "0x00";
                result[2] = kHexDigits[(vk >> 4) & 0x0FU];
                result[3] = kHexDigits[vk & 0x0FU];
                return result;
            }

            std::string digits;
            uint32_t value = vk;
            while (value > 0)
            {
                digits.push_back(kHexDigits[value & 0x0FU]);
                value >>= 4;
            }

            std::string result = "0x";
            result.reserve(2U + digits.size());
            for (auto it = digits.rbegin(); it != digits.rend(); ++it)
            {
                result.push_back(*it);
            }
            return result;
        }
    }

    bool IsModifierVk(uint32_t vk) noexcept
    {
        switch (vk)
        {
        case kVkShift:
        case kVkLShift:
        case kVkRShift:
        case kVkControl:
        case kVkLControl:
        case kVkRControl:
        case kVkMenu:
        case kVkLMenu:
        case kVkRMenu:
        case kVkLWin:
        case kVkRWin:
            return true;
        default:
            return false;
        }
    }

    bool IsValidBinding(const HotkeyChord& chord) noexcept
    {
        if (IsUnassigned(chord))
        {
            return true;
        }
        if (chord.code > 255U || IsModifierVk(chord.code))
        {
            return false;
        }
        return HasAnyModifier(chord) || IsFunctionKeyAllowedAlone(chord.code);
    }

    std::string VkCodeToKeyName(uint32_t vk)
    {
        if (vk >= static_cast<uint32_t>('A') && vk <= static_cast<uint32_t>('Z'))
        {
            return std::string(1U, static_cast<char>(vk));
        }
        if (vk >= static_cast<uint32_t>('0') && vk <= static_cast<uint32_t>('9'))
        {
            return std::string(1U, static_cast<char>(vk));
        }
        if (vk >= kVkF1 && vk <= kVkF24)
        {
            return "F" + std::to_string(vk - kVkF1 + 1U);
        }

        switch (vk)
        {
        case 0x20U: return "SPACE";
        case 0x09U: return "TAB";
        case 0x0DU: return "ENTER";
        case 0x1BU: return "ESC";
        case 0x08U: return "BACKSPACE";
        case 0x2EU: return "DELETE";
        case 0x2DU: return "INS";
        case 0x24U: return "HOME";
        case 0x23U: return "END";
        case 0x21U: return "PGUP";
        case 0x22U: return "PGDN";
        case 0x25U: return "LEFT";
        case 0x26U: return "UP";
        case 0x27U: return "RIGHT";
        case 0x28U: return "DOWN";
        case 0xBAU: return ";";
        case 0xBBU: return "=";
        case 0xBCU: return ",";
        case 0xBDU: return "-";
        case 0xBEU: return ".";
        case 0xBFU: return "/";
        case 0xC0U: return "`";
        case 0xDBU: return "[";
        case 0xDCU: return "\\";
        case 0xDDU: return "]";
        case 0xDEU: return "'";
        default:    return FormatUpperHex(vk);
        }
    }

    std::string VkCodeToKeyLabel(uint32_t vk)
    {
        if (vk >= kVkNumpad0 && vk <= kVkNumpad9)
        {
            return "Num " + std::to_string(vk - kVkNumpad0);
        }

        switch (vk)
        {
        case 0x20U: return "Space";
        case 0x09U: return "Tab";
        case 0x0DU: return "Enter";
        case 0x1BU: return "Esc";
        case 0x08U: return "Backspace";
        case 0x2EU: return "Delete";
        case 0x2DU: return "Insert";
        case 0x24U: return "Home";
        case 0x23U: return "End";
        case 0x21U: return "Page Up";
        case 0x22U: return "Page Down";
        case 0x25U: return "Left";
        case 0x26U: return "Up";
        case 0x27U: return "Right";
        case 0x28U: return "Down";
        case 0x03U: return "Break";
        case 0x0CU: return "Clear";
        case 0x13U: return "Pause";
        case 0x14U: return "Caps Lock";
        case 0x15U: return "Han/Eng";
        case 0x19U: return "Hanja";
        case 0x29U: return "Select";
        case 0x2AU: return "Print";
        case 0x2BU: return "Execute";
        case 0x2CU: return "Print Screen";
        case 0x2FU: return "Help";
        case 0x5DU: return "Menu";
        case 0x5FU: return "Sleep";
        case 0x6AU: return "Num *";
        case 0x6BU: return "Num +";
        case 0x6CU: return "Num Separator";
        case 0x6DU: return "Num -";
        case 0x6EU: return "Num .";
        case 0x6FU: return "Num /";
        case 0x90U: return "Num Lock";
        case 0x91U: return "Scroll Lock";
        case 0xA6U: return "Browser Back";
        case 0xA7U: return "Browser Forward";
        case 0xA8U: return "Browser Refresh";
        case 0xA9U: return "Browser Stop";
        case 0xAAU: return "Browser Search";
        case 0xABU: return "Browser Favorites";
        case 0xACU: return "Browser Home";
        case 0xADU: return "Mute";
        case 0xAEU: return "Volume Down";
        case 0xAFU: return "Volume Up";
        case 0xB0U: return "Next Track";
        case 0xB1U: return "Previous Track";
        case 0xB2U: return "Media Stop";
        case 0xB3U: return "Play/Pause";
        case 0xB4U: return "Mail";
        case 0xB5U: return "Media Select";
        case 0xB6U: return "App 1";
        case 0xB7U: return "App 2";
        default:    return VkCodeToKeyName(vk);
        }
    }

    std::vector<std::string> ToChips(const HotkeyChord& chord)
    {
        std::vector<std::string> chips;
        if (IsUnassigned(chord))
        {
            return chips;
        }

        chips.reserve(5U);
        if (chord.win)
        {
            chips.emplace_back("Win");
        }
        if (chord.ctrl)
        {
            chips.emplace_back("Ctrl");
        }
        if (chord.alt)
        {
            chips.emplace_back("Alt");
        }
        if (chord.shift)
        {
            chips.emplace_back("Shift");
        }
        chips.push_back(VkCodeToKeyLabel(chord.code));
        return chips;
    }

    std::string ToDisplayString(const HotkeyChord& chord)
    {
        if (IsUnassigned(chord))
        {
            return {};
        }

        const std::vector<std::string> chips = ToChips(chord);
        std::string result;
        for (size_t i = 0; i < chips.size(); ++i)
        {
            if (i > 0U)
            {
                result.append(" + ");
            }
            result.append(chips[i]);
        }
        return result;
    }

    bool TryParseHotkeyFromJson(const JsonValue& node, HotkeyChord& outChord)
    {
        if (node.type != JsonType::Object)
        {
            return false;
        }

        const JsonValue* target = &node;
        if (const JsonValue* wrapped = node.FindObjectField("value"); wrapped != nullptr)
        {
            if (wrapped->type != JsonType::Object)
            {
                return false;
            }
            target = wrapped;
        }

        const JsonValue* codeField = target->FindObjectField("code");
        if (codeField == nullptr)
        {
            return false;
        }

        int64_t codeValue = 0;
        if (!codeField->TryGetInt64(codeValue) || codeValue < 0 || codeValue > 255)
        {
            return false;
        }

        HotkeyChord parsed{};
        parsed.code = static_cast<uint32_t>(codeValue);
        if (!TryReadOptionalBool(*target, "win", parsed.win) ||
            !TryReadOptionalBool(*target, "ctrl", parsed.ctrl) ||
            !TryReadOptionalBool(*target, "alt", parsed.alt) ||
            !TryReadOptionalBool(*target, "shift", parsed.shift))
        {
            return false;
        }

        outChord = parsed;
        return true;
    }

    JsonValue SerializeHotkeyToJson(const HotkeyChord& chord, bool wrappedInValue)
    {
        JsonValue inner = JsonValue::MakeObject();
        inner.SetObjectField("win", JsonValue::MakeBool(chord.win));
        inner.SetObjectField("ctrl", JsonValue::MakeBool(chord.ctrl));
        inner.SetObjectField("alt", JsonValue::MakeBool(chord.alt));
        inner.SetObjectField("shift", JsonValue::MakeBool(chord.shift));
        inner.SetObjectField("code", JsonValue::MakeInt(static_cast<int64_t>(chord.code)));
        inner.SetObjectField("key", JsonValue::MakeString(IsUnassigned(chord) ? std::string{} : VkCodeToKeyName(chord.code)));

        if (!wrappedInValue)
        {
            return inner;
        }

        JsonValue wrapper = JsonValue::MakeObject();
        wrapper.SetObjectField("value", std::move(inner));
        return wrapper;
    }

    std::vector<HotkeyConflict> FindInternalConflicts(std::span<const HotkeyBindingEntry> entries)
    {
        std::vector<HotkeyConflict> conflicts;
        for (size_t i = 0; i < entries.size(); ++i)
        {
            if (IsUnassigned(entries[i].chord))
            {
                continue;
            }

            std::vector<size_t> matches;
            for (size_t j = 0; j < entries.size(); ++j)
            {
                if (i == j || IsUnassigned(entries[j].chord))
                {
                    continue;
                }
                if (entries[i].chord == entries[j].chord)
                {
                    matches.push_back(entries[j].rowIndex);
                }
            }

            if (!matches.empty())
            {
                conflicts.push_back(HotkeyConflict{ entries[i].rowIndex, std::move(matches) });
            }
        }
        return conflicts;
    }
}
