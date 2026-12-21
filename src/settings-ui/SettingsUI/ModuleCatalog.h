#pragma once

#include "Hotkey.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace SettingsGui
{
    inline constexpr int kModuleCount = 14;

    struct IconAccentInfo
    {
        int atlasIndex = -1;
        uint32_t colorOnRgb = 0;
        uint32_t colorOffRgb = 0;
    };

    struct EnumOption
    {
        int value = 0;
        std::wstring_view label;
    };

    enum class ShortcutRowKind : uint8_t
    {
        Chord,
        Enum,
        Bool
    };

    struct ShortcutRowDescriptor
    {
        std::wstring_view moduleKey;
        std::wstring_view propertyKey;
        std::wstring_view actionLabel;
        ShortcutRowKind kind = ShortcutRowKind::Chord;
        bool wrappedInValue = false;
        HotkeyChord defaultChord{};
        int defaultIntValue = 0;
        std::span<const EnumOption> enumOptions{};
        bool defaultBoolValue = false;
    };

    struct ModuleDescriptor
    {
        std::wstring_view settingsKey;
        std::wstring_view displayName;
        std::wstring_view dllFileName;
        std::wstring_view iconId;
        int atlasIndex = -1;
        IconAccentInfo accent{};
        bool defaultEnabled = true;
        std::wstring_view description;
    };

    std::span<const ModuleDescriptor> GetModuleCatalog() noexcept;
    const ModuleDescriptor* FindModuleDescriptor(std::wstring_view settingsKey) noexcept;
    int FindDefaultSlotIndex(std::wstring_view settingsKey) noexcept;

    std::span<const ShortcutRowDescriptor> GetShortcutRows() noexcept;
    std::vector<size_t> GetShortcutRowIndicesForModule(std::wstring_view settingsKey);
}
