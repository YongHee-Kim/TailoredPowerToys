#include "pch.h"
#include "ColorPickerSettings.h"

#include <ShlObj.h>
#include <common/SettingsAPI/settings_root.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace ColorPickerCore
{
    namespace
    {
        namespace wjson = winrt::Windows::Data::Json;

        std::string StripUtf8Bom(std::string_view input)
        {
            if (input.size() >= 3 &&
                static_cast<unsigned char>(input[0]) == 0xEF &&
                static_cast<unsigned char>(input[1]) == 0xBB &&
                static_cast<unsigned char>(input[2]) == 0xBF)
            {
                return std::string(input.substr(3));
            }
            return std::string(input);
        }

        bool HasTypedKey(const wjson::JsonObject& obj, std::wstring_view key, wjson::JsonValueType type)
        {
            return obj.HasKey(key) && obj.GetNamedValue(key).ValueType() == type;
        }

        bool ReadBoolOrWrapped(const wjson::JsonObject& props, std::wstring_view key, bool defaultValue)
        {
            if (!props.HasKey(key))
            {
                return defaultValue;
            }

            const auto val = props.GetNamedValue(key);
            if (val.ValueType() == wjson::JsonValueType::Boolean)
            {
                return val.GetBoolean();
            }

            if (val.ValueType() == wjson::JsonValueType::Object)
            {
                const auto nested = val.GetObjectW();
                if (HasTypedKey(nested, L"value", wjson::JsonValueType::Boolean))
                {
                    return nested.GetNamedBoolean(L"value");
                }
            }

            return defaultValue;
        }

        int ReadClampedInt(const wjson::JsonObject& props, std::wstring_view key, int defaultValue, int minVal, int maxVal)
        {
            if (!HasTypedKey(props, key, wjson::JsonValueType::Number))
            {
                return defaultValue;
            }

            const double num = props.GetNamedNumber(key);
            if (!std::isfinite(num))
            {
                return defaultValue;
            }

            const long long rounded = std::llround(num);
            if (rounded < static_cast<long long>(minVal))
            {
                return minVal;
            }
            if (rounded > static_cast<long long>(maxVal))
            {
                return maxVal;
            }
            return static_cast<int>(rounded);
        }

        std::string ReadUtf8String(const wjson::JsonObject& obj, std::wstring_view key, std::string defaultValue)
        {
            if (!HasTypedKey(obj, key, wjson::JsonValueType::String))
            {
                return defaultValue;
            }
            return winrt::to_string(obj.GetNamedString(key));
        }

        bool EqualsIgnoreCase(std::string_view a, std::string_view b)
        {
            if (a.size() != b.size())
            {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i)
            {
                const unsigned char ca = static_cast<unsigned char>(a[i]);
                const unsigned char cb = static_cast<unsigned char>(b[i]);
                if (std::tolower(ca) != std::tolower(cb))
                {
                    return false;
                }
            }
            return true;
        }

        bool WriteUtf8Atomic(const std::filesystem::path& path, const std::string& content)
        {
            std::error_code ec;
            if (path.has_parent_path())
            {
                std::filesystem::create_directories(path.parent_path(), ec);
                if (ec)
                {
                    return false;
                }
            }

            std::filesystem::path tempPath = path;
            tempPath += L".tmp";

            {
                std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
                if (!out.is_open())
                {
                    return false;
                }
                out.write(content.data(), static_cast<std::streamsize>(content.size()));
                out.flush();
                if (!out.good())
                {
                    return false;
                }
            }

            if (!MoveFileExW(tempPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                DeleteFileW(tempPath.c_str());
                return false;
            }

            return true;
        }

        std::optional<std::string> ReadUtf8File(const std::filesystem::path& path)
        {
            std::ifstream in(path, std::ios::binary);
            if (!in.is_open())
            {
                return std::nullopt;
            }

            using Iter = std::istreambuf_iterator<char>;
            return std::string(Iter{ in }, Iter{});
        }
    }

    ColorPickerSettings MakeDefaultSettings()
    {
        ColorPickerSettings settings{};
        settings.activationShortcut = HotkeyConfig{};
        settings.changeCursor = false;
        settings.copiedColorRepresentation = "HEX";
        settings.activationAction = ActivationAction::OpenColorPicker;
        settings.primaryClickAction = ClickAction::PickColorThenEditor;
        settings.middleClickAction = ClickAction::PickColorAndClose;
        settings.secondaryClickAction = ClickAction::Close;
        settings.colorHistoryLimit = 20;
        settings.showColorName = false;

        const auto& defaults = GetDefaultColorFormats();
        settings.colorFormats.reserve(defaults.size());
        for (const auto& fmt : defaults)
        {
            settings.colorFormats.push_back(ColorFormatConfig{
                fmt.name,
                fmt.defaultEnabled,
                fmt.defaultFormat,
            });
        }

        return settings;
    }

    ColorPickerSettings ParseSettingsJson(std::string_view jsonText)
    {
        ColorPickerSettings settings = MakeDefaultSettings();
        const std::string cleaned = StripUtf8Bom(jsonText);
        if (cleaned.empty())
        {
            return settings;
        }

        try
        {
            wjson::JsonObject root;
            if (!wjson::JsonObject::TryParse(winrt::to_hstring(cleaned), root))
            {
                return settings;
            }

            if (!HasTypedKey(root, L"properties", wjson::JsonValueType::Object))
            {
                return settings;
            }

            const auto props = root.GetNamedObject(L"properties");

            if (HasTypedKey(props, L"ActivationShortcut", wjson::JsonValueType::Object))
            {
                const auto shortcutObj = props.GetNamedObject(L"ActivationShortcut");
                HotkeyConfig parsed{};
                if (HasTypedKey(shortcutObj, L"code", wjson::JsonValueType::Number))
                {
                    const double codeNum = shortcutObj.GetNamedNumber(L"code");
                    if (std::isfinite(codeNum) && codeNum >= 0.0 && codeNum <= 255.0)
                    {
                        parsed.code = static_cast<int>(std::llround(codeNum));
                        parsed.win = HasTypedKey(shortcutObj, L"win", wjson::JsonValueType::Boolean)
                                         ? shortcutObj.GetNamedBoolean(L"win")
                                         : false;
                        parsed.ctrl = HasTypedKey(shortcutObj, L"ctrl", wjson::JsonValueType::Boolean)
                                          ? shortcutObj.GetNamedBoolean(L"ctrl")
                                          : false;
                        parsed.alt = HasTypedKey(shortcutObj, L"alt", wjson::JsonValueType::Boolean)
                                         ? shortcutObj.GetNamedBoolean(L"alt")
                                         : false;
                        parsed.shift = HasTypedKey(shortcutObj, L"shift", wjson::JsonValueType::Boolean)
                                           ? shortcutObj.GetNamedBoolean(L"shift")
                                           : false;
                        parsed.key = HasTypedKey(shortcutObj, L"key", wjson::JsonValueType::String)
                                         ? std::wstring(shortcutObj.GetNamedString(L"key"))
                                         : L"";
                        settings.activationShortcut = std::move(parsed);
                    }
                }
            }

            settings.changeCursor = ReadBoolOrWrapped(props, L"changecursor", settings.changeCursor);
            settings.showColorName = ReadBoolOrWrapped(props, L"showcolorname", settings.showColorName);
            settings.copiedColorRepresentation = ReadUtf8String(props, L"copiedcolorrepresentation", settings.copiedColorRepresentation);

            settings.activationAction = static_cast<ActivationAction>(
                ReadClampedInt(props, L"activationaction", static_cast<int>(settings.activationAction), 0, 1));
            settings.primaryClickAction = static_cast<ClickAction>(
                ReadClampedInt(props, L"primaryclickaction", static_cast<int>(settings.primaryClickAction), 0, 2));
            settings.middleClickAction = static_cast<ClickAction>(
                ReadClampedInt(props, L"middleclickaction", static_cast<int>(settings.middleClickAction), 0, 2));
            settings.secondaryClickAction = static_cast<ClickAction>(
                ReadClampedInt(props, L"secondaryclickaction", static_cast<int>(settings.secondaryClickAction), 0, 2));

            settings.colorHistoryLimit = ReadClampedInt(props, L"colorhistorylimit", settings.colorHistoryLimit, 1, 100);

            if (HasTypedKey(props, L"visiblecolorformats", wjson::JsonValueType::Object))
            {
                const auto formatsObj = props.GetNamedObject(L"visiblecolorformats");
                for (const auto& pair : formatsObj)
                {
                    if (pair.Value().ValueType() != wjson::JsonValueType::Object)
                    {
                        continue;
                    }

                    const auto entry = pair.Value().GetObjectW();
                    if (!HasTypedKey(entry, L"Key", wjson::JsonValueType::Boolean) ||
                        !HasTypedKey(entry, L"Value", wjson::JsonValueType::String))
                    {
                        continue;
                    }

                    const std::string name = winrt::to_string(pair.Key());
                    const bool enabled = entry.GetNamedBoolean(L"Key");
                    const std::string format = winrt::to_string(entry.GetNamedString(L"Value"));

                    auto it = std::find_if(settings.colorFormats.begin(), settings.colorFormats.end(), [&](const ColorFormatConfig& item) {
                        return item.name == name;
                    });
                    if (it != settings.colorFormats.end())
                    {
                        it->enabled = enabled;
                        it->format = format;
                    }
                    else
                    {
                        settings.colorFormats.push_back(ColorFormatConfig{ name, enabled, format });
                    }
                }
            }
        }
        catch (...)
        {
            return MakeDefaultSettings();
        }

        return settings;
    }

    std::string SerializeSettingsJson(const ColorPickerSettings& settings)
    {
        wjson::JsonObject shortcut;
        shortcut.SetNamedValue(L"win", wjson::JsonValue::CreateBooleanValue(settings.activationShortcut.win));
        shortcut.SetNamedValue(L"ctrl", wjson::JsonValue::CreateBooleanValue(settings.activationShortcut.ctrl));
        shortcut.SetNamedValue(L"alt", wjson::JsonValue::CreateBooleanValue(settings.activationShortcut.alt));
        shortcut.SetNamedValue(L"shift", wjson::JsonValue::CreateBooleanValue(settings.activationShortcut.shift));
        shortcut.SetNamedValue(L"code", wjson::JsonValue::CreateNumberValue(settings.activationShortcut.code));
        shortcut.SetNamedValue(L"key", wjson::JsonValue::CreateStringValue(settings.activationShortcut.key));

        wjson::JsonObject changeCursorObj;
        changeCursorObj.SetNamedValue(L"value", wjson::JsonValue::CreateBooleanValue(settings.changeCursor));

        wjson::JsonObject showColorNameObj;
        showColorNameObj.SetNamedValue(L"value", wjson::JsonValue::CreateBooleanValue(settings.showColorName));

        wjson::JsonObject visibleFormats;
        for (const auto& fmt : settings.colorFormats)
        {
            wjson::JsonObject entry;
            entry.SetNamedValue(L"Key", wjson::JsonValue::CreateBooleanValue(fmt.enabled));
            entry.SetNamedValue(L"Value", wjson::JsonValue::CreateStringValue(winrt::to_hstring(fmt.format)));
            visibleFormats.SetNamedValue(winrt::to_hstring(fmt.name), entry);
        }

        wjson::JsonObject props;
        props.SetNamedValue(L"ActivationShortcut", shortcut);
        props.SetNamedValue(L"changecursor", changeCursorObj);
        props.SetNamedValue(L"copiedcolorrepresentation", wjson::JsonValue::CreateStringValue(winrt::to_hstring(settings.copiedColorRepresentation)));
        props.SetNamedValue(L"activationaction", wjson::JsonValue::CreateNumberValue(std::clamp(static_cast<int>(settings.activationAction), 0, 1)));
        props.SetNamedValue(L"primaryclickaction", wjson::JsonValue::CreateNumberValue(std::clamp(static_cast<int>(settings.primaryClickAction), 0, 2)));
        props.SetNamedValue(L"middleclickaction", wjson::JsonValue::CreateNumberValue(std::clamp(static_cast<int>(settings.middleClickAction), 0, 2)));
        props.SetNamedValue(L"secondaryclickaction", wjson::JsonValue::CreateNumberValue(std::clamp(static_cast<int>(settings.secondaryClickAction), 0, 2)));
        props.SetNamedValue(L"colorhistorylimit", wjson::JsonValue::CreateNumberValue(std::clamp(settings.colorHistoryLimit, 1, 100)));
        props.SetNamedValue(L"showcolorname", showColorNameObj);
        props.SetNamedValue(L"visiblecolorformats", visibleFormats);

        wjson::JsonObject root;
        root.SetNamedValue(L"name", wjson::JsonValue::CreateStringValue(L"ColorPicker"));
        root.SetNamedValue(L"version", wjson::JsonValue::CreateStringValue(L"1.0"));
        root.SetNamedValue(L"properties", props);

        return winrt::to_string(root.Stringify());
    }

    std::string ResolveCopiedFormatString(const ColorPickerSettings& settings)
    {
        for (const auto& fmt : settings.colorFormats)
        {
            if (EqualsIgnoreCase(fmt.name, settings.copiedColorRepresentation))
            {
                return fmt.format;
            }
        }
        for (const auto& fmt : settings.colorFormats)
        {
            if (EqualsIgnoreCase(fmt.name, "HEX"))
            {
                return fmt.format;
            }
        }
        return "%Rex%Grx%Blx";
    }

    std::vector<RgbColor> ParseColorHistoryJson(std::string_view jsonText)
    {
        std::vector<RgbColor> history;
        const std::string cleaned = StripUtf8Bom(jsonText);
        if (cleaned.empty())
        {
            return history;
        }

        try
        {
            wjson::JsonArray array;
            if (!wjson::JsonArray::TryParse(winrt::to_hstring(cleaned), array))
            {
                return history;
            }

            for (const auto& item : array)
            {
                if (item.ValueType() != wjson::JsonValueType::String)
                {
                    continue;
                }

                const std::string encoded = winrt::to_string(item.GetString());
                if (const auto parsed = ParseHistoryColor(encoded); parsed.has_value())
                {
                    history.push_back(*parsed);
                }
            }
        }
        catch (...)
        {
            return {};
        }

        return history;
    }

    std::string SerializeColorHistoryJson(const std::vector<RgbColor>& history)
    {
        wjson::JsonArray array;
        for (const auto& color : history)
        {
            array.Append(wjson::JsonValue::CreateStringValue(winrt::to_hstring(FormatHistoryColor(color))));
        }
        return winrt::to_string(array.Stringify());
    }

    void PrependColorHistory(std::vector<RgbColor>& history, RgbColor color, int limit)
    {
        const size_t clampedLimit = static_cast<size_t>(std::clamp(limit, 1, 100));
        history.erase(
            std::remove(history.begin(), history.end(), color),
            history.end());
        history.insert(history.begin(), color);
        if (history.size() > clampedLimit)
        {
            history.resize(clampedLimit);
        }
    }

    std::filesystem::path GetColorPickerFolderPath()
    {
        PWSTR localAppData = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData != nullptr)
        {
            std::filesystem::path folder(localAppData);
            CoTaskMemFree(localAppData);
            folder /= PTSettingsHelper::settings_root_folder;
            folder /= L"ColorPicker";
            return folder;
        }
        return std::filesystem::path(L"ColorPicker");
    }

    std::filesystem::path GetSettingsFilePath()
    {
        return GetColorPickerFolderPath() / L"settings.json";
    }

    std::filesystem::path GetHistoryFilePath()
    {
        return GetColorPickerFolderPath() / L"colorHistory.json";
    }

    ColorPickerSettings LoadSettingsFromFile(const std::filesystem::path& path, bool createIfMissing)
    {
        std::error_code ec;
        if (!std::filesystem::exists(path, ec))
        {
            ColorPickerSettings defaults = MakeDefaultSettings();
            if (createIfMissing)
            {
                SaveSettingsToFile(path, defaults);
            }
            return defaults;
        }

        const auto content = ReadUtf8File(path);
        if (!content.has_value())
        {
            return MakeDefaultSettings();
        }
        return ParseSettingsJson(*content);
    }

    bool SaveSettingsToFile(const std::filesystem::path& path, const ColorPickerSettings& settings)
    {
        return WriteUtf8Atomic(path, SerializeSettingsJson(settings));
    }

    std::vector<RgbColor> LoadColorHistoryFromFile(const std::filesystem::path& path)
    {
        const auto content = ReadUtf8File(path);
        if (!content.has_value())
        {
            return {};
        }
        return ParseColorHistoryJson(*content);
    }

    bool SaveColorHistoryToFile(const std::filesystem::path& path, const std::vector<RgbColor>& history)
    {
        return WriteUtf8Atomic(path, SerializeColorHistoryJson(history));
    }
}
