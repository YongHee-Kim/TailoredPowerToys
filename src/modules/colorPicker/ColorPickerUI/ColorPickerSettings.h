#pragma once

#include "ColorFormatEngine.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ColorPickerCore
{
    enum class ActivationAction : int
    {
        OpenEditor = 0,
        OpenColorPicker = 1,
    };

    enum class ClickAction : int
    {
        PickColorThenEditor = 0,
        PickColorAndClose = 1,
        Close = 2,
    };

    struct HotkeyConfig
    {
        bool win = true;
        bool ctrl = false;
        bool alt = false;
        bool shift = true;
        int code = 0x43; // 'C'
        std::wstring key = L"C";
    };

    struct ColorFormatConfig
    {
        std::string name;
        bool enabled = false;
        std::string format;
    };

    struct ColorPickerSettings
    {
        HotkeyConfig activationShortcut;
        bool changeCursor = false;
        std::string copiedColorRepresentation = "HEX";
        ActivationAction activationAction = ActivationAction::OpenColorPicker;
        ClickAction primaryClickAction = ClickAction::PickColorThenEditor;
        ClickAction middleClickAction = ClickAction::PickColorAndClose;
        ClickAction secondaryClickAction = ClickAction::Close;
        int colorHistoryLimit = 20;
        bool showColorName = false;
        std::vector<ColorFormatConfig> colorFormats;
    };

    ColorPickerSettings MakeDefaultSettings();
    ColorPickerSettings ParseSettingsJson(std::string_view jsonText);
    std::string SerializeSettingsJson(const ColorPickerSettings& settings);

    std::string ResolveCopiedFormatString(const ColorPickerSettings& settings);

    std::vector<RgbColor> ParseColorHistoryJson(std::string_view jsonText);
    std::string SerializeColorHistoryJson(const std::vector<RgbColor>& history);
    void PrependColorHistory(std::vector<RgbColor>& history, RgbColor color, int limit);

    std::filesystem::path GetColorPickerFolderPath();
    std::filesystem::path GetSettingsFilePath();
    std::filesystem::path GetHistoryFilePath();

    ColorPickerSettings LoadSettingsFromFile(const std::filesystem::path& path, bool createIfMissing = true);
    bool SaveSettingsToFile(const std::filesystem::path& path, const ColorPickerSettings& settings);

    std::vector<RgbColor> LoadColorHistoryFromFile(const std::filesystem::path& path);
    bool SaveColorHistoryToFile(const std::filesystem::path& path, const std::vector<RgbColor>& history);
}
