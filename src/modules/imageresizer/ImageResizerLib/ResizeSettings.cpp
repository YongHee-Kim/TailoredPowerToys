#include "pch.h"
#include "ResizeSettings.h"

#include <common/SettingsAPI/settings_helpers.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace imageresizer
{
    namespace
    {
        using winrt::Windows::Data::Json::IJsonValue;
        using winrt::Windows::Data::Json::JsonArray;
        using winrt::Windows::Data::Json::JsonObject;
        using winrt::Windows::Data::Json::JsonValue;
        using winrt::Windows::Data::Json::JsonValueType;

        IJsonValue Unwrap(const JsonObject& props, const wchar_t* key)
        {
            if (!props.HasKey(key))
            {
                return nullptr;
            }
            const auto val = props.GetNamedValue(key);
            if (val.ValueType() == JsonValueType::Object)
            {
                const auto obj = val.GetObjectW();
                if (obj.HasKey(L"value"))
                {
                    return obj.GetNamedValue(L"value");
                }
            }
            return val;
        }

        JsonObject WrapValue(const IJsonValue& v)
        {
            JsonObject o;
            o.SetNamedValue(L"value", v);
            return o;
        }

        bool ReadBool(const JsonObject& props, const wchar_t* key, bool def)
        {
            const auto v = Unwrap(props, key);
            return (v && v.ValueType() == JsonValueType::Boolean) ? v.GetBoolean() : def;
        }

        int ReadInt(const JsonObject& props, const wchar_t* key, int def)
        {
            const auto v = Unwrap(props, key);
            if (!v || v.ValueType() != JsonValueType::Number)
            {
                return def;
            }
            const double d = v.GetNumber();
            return std::isfinite(d) ? static_cast<int>(std::llround(d)) : def;
        }

        std::wstring ReadString(const JsonObject& props, const wchar_t* key, const std::wstring& def)
        {
            const auto v = Unwrap(props, key);
            return (v && v.ValueType() == JsonValueType::String) ? std::wstring(v.GetString()) : def;
        }

        IJsonValue FindFieldCaseInsensitive(const JsonObject& obj, const wchar_t* pascalName, const wchar_t* camelName)
        {
            if (obj.HasKey(pascalName))
                return obj.GetNamedValue(pascalName);
            if (obj.HasKey(camelName))
                return obj.GetNamedValue(camelName);
            return nullptr;
        }

        ResizeSize ParseSizeObject(const JsonObject& obj, const ResizeSize& fallback)
        {
            ResizeSize s = fallback;
            if (const auto v = FindFieldCaseInsensitive(obj, L"Id", L"id"); v && v.ValueType() == JsonValueType::Number)
            {
                s.id = static_cast<int>(std::llround(v.GetNumber()));
            }
            if (const auto v = FindFieldCaseInsensitive(obj, L"Name", L"name"); v && v.ValueType() == JsonValueType::String)
            {
                s.name = std::wstring(v.GetString());
            }
            if (const auto v = FindFieldCaseInsensitive(obj, L"Fit", L"fit"); v && v.ValueType() == JsonValueType::Number)
            {
                const int fit = static_cast<int>(std::llround(v.GetNumber()));
                if (fit >= 0 && fit <= 2)
                {
                    s.fit = static_cast<ResizeFit>(fit);
                }
            }
            if (const auto v = FindFieldCaseInsensitive(obj, L"Width", L"width"); v && v.ValueType() == JsonValueType::Number)
            {
                const double w = v.GetNumber();
                s.width = (std::isfinite(w) && w >= 0.0) ? w : 0.0;
            }
            if (const auto v = FindFieldCaseInsensitive(obj, L"Height", L"height"); v && v.ValueType() == JsonValueType::Number)
            {
                const double h = v.GetNumber();
                s.height = (std::isfinite(h) && h >= 0.0) ? h : 0.0;
            }
            if (const auto v = FindFieldCaseInsensitive(obj, L"Unit", L"unit"); v && v.ValueType() == JsonValueType::Number)
            {
                const int unit = static_cast<int>(std::llround(v.GetNumber()));
                if (unit >= 0 && unit <= 3)
                {
                    s.unit = static_cast<ResizeUnit>(unit);
                }
            }
            if (const auto v = FindFieldCaseInsensitive(obj, L"ShowHeight", L"showHeight"); v && v.ValueType() == JsonValueType::Boolean)
            {
                s.showHeight = v.GetBoolean();
            }
            return s;
        }

        JsonObject SizeToJson(const ResizeSize& s, bool includeId)
        {
            JsonObject o;
            if (includeId)
            {
                o.SetNamedValue(L"Id", JsonValue::CreateNumberValue(s.id));
            }
            o.SetNamedValue(L"Name", JsonValue::CreateStringValue(s.name));
            o.SetNamedValue(L"Fit", JsonValue::CreateNumberValue(static_cast<int>(s.fit)));
            o.SetNamedValue(L"Width", JsonValue::CreateNumberValue(s.width));
            o.SetNamedValue(L"Height", JsonValue::CreateNumberValue(s.height));
            o.SetNamedValue(L"Unit", JsonValue::CreateNumberValue(static_cast<int>(s.unit)));
            o.SetNamedValue(L"ShowHeight", JsonValue::CreateBooleanValue(s.showHeight));
            return o;
        }

        std::wstring ReadFileUtf8(const std::wstring& path)
        {
            HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE)
            {
                return {};
            }
            LARGE_INTEGER size{};
            std::string utf8;
            if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < 8 * 1024 * 1024)
            {
                utf8.resize(static_cast<size_t>(size.QuadPart));
                DWORD read = 0;
                if (!ReadFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &read, nullptr))
                {
                    read = 0;
                }
                utf8.resize(read);
            }
            CloseHandle(h);
            if (utf8.size() >= 3 &&
                static_cast<unsigned char>(utf8[0]) == 0xEFU &&
                static_cast<unsigned char>(utf8[1]) == 0xBBU &&
                static_cast<unsigned char>(utf8[2]) == 0xBFU)
            {
                utf8.erase(0, 3);
            }
            if (utf8.empty())
            {
                return {};
            }
            const int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
            if (len <= 0)
            {
                return {};
            }
            std::wstring out(static_cast<size_t>(len), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
            return out;
        }

        bool WriteFileUtf8Atomic(const std::wstring& path, const std::wstring& text)
        {
            std::error_code ec;
            const auto parent = std::filesystem::path(path).parent_path();
            if (!parent.empty())
            {
                std::filesystem::create_directories(parent, ec);
            }

            std::string utf8;
            if (!text.empty())
            {
                const int len = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
                if (len <= 0)
                {
                    return false;
                }
                utf8.resize(static_cast<size_t>(len));
                WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), utf8.data(), len, nullptr, nullptr);
            }

            const std::wstring tmpPath = path + L".tmp";
            HANDLE h = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE)
            {
                return false;
            }
            DWORD written = 0;
            const bool ok = (utf8.empty() || (WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr) && written == utf8.size())) && FlushFileBuffers(h);
            CloseHandle(h);
            if (!ok || !MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                DeleteFileW(tmpPath.c_str());
                return false;
            }
            return true;
        }
    }

    std::wstring DefaultSettingsPath()
    {
        return PTSettingsHelper::get_module_save_folder_location(L"Image Resizer") + L"\\settings.json";
    }

    ImageResizerSettings LoadSettingsFromJson(std::wstring_view jsonText)
    {
        ImageResizerSettings s = ImageResizerSettings::Defaults();
        if (jsonText.empty())
        {
            return s;
        }

        JsonObject root;
        if (!JsonObject::TryParse(jsonText, root))
        {
            return s;
        }

        JsonObject props = root;
        if (root.HasKey(L"properties"))
        {
            const auto p = root.GetNamedValue(L"properties");
            if (p.ValueType() == JsonValueType::Object)
            {
                props = p.GetObjectW();
            }
        }

        s.selectedSizeIndex = ReadInt(props, L"imageresizer_selectedSizeIndex", s.selectedSizeIndex);
        s.shrinkOnly = ReadBool(props, L"imageresizer_shrinkOnly", s.shrinkOnly);
        s.replace = ReadBool(props, L"imageresizer_replace", s.replace);
        s.ignoreOrientation = ReadBool(props, L"imageresizer_ignoreOrientation", s.ignoreOrientation);
        s.removeMetadata = ReadBool(props, L"imageresizer_removeMetadata", s.removeMetadata);
        s.jpegQualityLevel = std::clamp(ReadInt(props, L"imageresizer_jpegQualityLevel", s.jpegQualityLevel), 1, 100);
        const int interlace = ReadInt(props, L"imageresizer_pngInterlaceOption", static_cast<int>(s.pngInterlaceOption));
        if (interlace >= 0 && interlace <= 2)
        {
            s.pngInterlaceOption = static_cast<PngInterlaceOption>(interlace);
        }
        const int tiff = ReadInt(props, L"imageresizer_tiffCompressOption", static_cast<int>(s.tiffCompressOption));
        if (tiff >= 0 && tiff <= 6)
        {
            s.tiffCompressOption = static_cast<TiffCompressOption>(tiff);
        }
        s.fileNameFormat = ReadString(props, L"imageresizer_fileName", s.fileNameFormat);
        if (s.fileNameFormat.empty())
        {
            s.fileNameFormat = L"%1 (%2)";
        }
        s.keepDateModified = ReadBool(props, L"imageresizer_keepDateModified", s.keepDateModified);
        s.fallbackEncoder = ReadString(props, L"imageresizer_fallbackEncoder", s.fallbackEncoder);

        if (const auto sizesVal = Unwrap(props, L"imageresizer_sizes"); sizesVal && sizesVal.ValueType() == JsonValueType::Array)
        {
            std::vector<ResizeSize> parsedSizes;
            const auto arr = sizesVal.GetArray();
            for (uint32_t i = 0; i < arr.Size(); ++i)
            {
                if (arr.GetAt(i).ValueType() == JsonValueType::Object)
                {
                    ResizeSize fallback{};
                    fallback.id = static_cast<int>(i);
                    parsedSizes.push_back(ParseSizeObject(arr.GetAt(i).GetObjectW(), fallback));
                }
            }
            if (!parsedSizes.empty())
            {
                s.sizes = std::move(parsedSizes);
            }
        }

        if (const auto customVal = Unwrap(props, L"imageresizer_customSize"); customVal && customVal.ValueType() == JsonValueType::Object)
        {
            s.customSize = ParseSizeObject(customVal.GetObjectW(), s.customSize);
        }

        if (s.selectedSizeIndex < 0 || static_cast<size_t>(s.selectedSizeIndex) > s.sizes.size())
        {
            s.selectedSizeIndex = 0;
        }
        return s;
    }

    std::wstring SaveSettingsToJson(const ImageResizerSettings& s, std::wstring_view existingJsonText)
    {
        JsonObject root;
        if (existingJsonText.empty() || !JsonObject::TryParse(existingJsonText, root))
        {
            root = JsonObject{};
        }

        root.SetNamedValue(L"name", JsonValue::CreateStringValue(L"Image Resizer"));
        root.SetNamedValue(L"version", JsonValue::CreateStringValue(L"1.0"));

        JsonObject props;
        if (root.HasKey(L"properties") && root.GetNamedValue(L"properties").ValueType() == JsonValueType::Object)
        {
            props = root.GetNamedObject(L"properties");
        }

        props.SetNamedValue(L"imageresizer_selectedSizeIndex", WrapValue(JsonValue::CreateNumberValue(s.selectedSizeIndex)));
        props.SetNamedValue(L"imageresizer_shrinkOnly", WrapValue(JsonValue::CreateBooleanValue(s.shrinkOnly)));
        props.SetNamedValue(L"imageresizer_replace", WrapValue(JsonValue::CreateBooleanValue(s.replace)));
        props.SetNamedValue(L"imageresizer_ignoreOrientation", WrapValue(JsonValue::CreateBooleanValue(s.ignoreOrientation)));
        props.SetNamedValue(L"imageresizer_removeMetadata", WrapValue(JsonValue::CreateBooleanValue(s.removeMetadata)));
        props.SetNamedValue(L"imageresizer_jpegQualityLevel", WrapValue(JsonValue::CreateNumberValue(std::clamp(s.jpegQualityLevel, 1, 100))));
        props.SetNamedValue(L"imageresizer_pngInterlaceOption", WrapValue(JsonValue::CreateNumberValue(static_cast<int>(s.pngInterlaceOption))));
        props.SetNamedValue(L"imageresizer_tiffCompressOption", WrapValue(JsonValue::CreateNumberValue(static_cast<int>(s.tiffCompressOption))));
        props.SetNamedValue(L"imageresizer_fileName", WrapValue(JsonValue::CreateStringValue(s.fileNameFormat)));
        props.SetNamedValue(L"imageresizer_keepDateModified", WrapValue(JsonValue::CreateBooleanValue(s.keepDateModified)));
        props.SetNamedValue(L"imageresizer_fallbackEncoder", WrapValue(JsonValue::CreateStringValue(s.fallbackEncoder)));

        JsonArray sizesArr;
        for (const auto& sz : s.sizes)
        {
            sizesArr.Append(SizeToJson(sz, true));
        }
        props.SetNamedValue(L"imageresizer_sizes", WrapValue(sizesArr));
        props.SetNamedValue(L"imageresizer_customSize", WrapValue(SizeToJson(s.customSize, false)));

        root.SetNamedValue(L"properties", props);
        return std::wstring(root.Stringify());
    }

    ImageResizerSettings LoadSettingsFromFile(const std::wstring& path)
    {
        return LoadSettingsFromJson(ReadFileUtf8(path));
    }

    bool SaveSettingsToFile(const ImageResizerSettings& settings, const std::wstring& path)
    {
        const std::wstring existing = ReadFileUtf8(path);
        return WriteFileUtf8Atomic(path, SaveSettingsToJson(settings, existing));
    }
}
