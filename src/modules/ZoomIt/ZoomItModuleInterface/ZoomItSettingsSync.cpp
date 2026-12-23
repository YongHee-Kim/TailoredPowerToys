#include "ZoomItSettingsSync.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>

#include <array>
#include <cmath>
#include <fstream>
#include <sstream>

namespace zoomit_sync
{
    namespace
    {
        constexpr std::array<const wchar_t*, 12> kZoomItHotkeyKeys = {
            L"ToggleKey",
            L"DrawToggleKey",
            L"BreakTimerKey",
            L"LiveZoomToggleKey",
            L"RecordToggleKey",
            L"SnipToggleKey",
            L"SnipSaveToggleKey",
            L"SnipOcrToggleKey",
            L"DemoTypeToggleKey",
            L"SnipPanoramaToggleKey",
            L"SnipPanoramaSaveToggleKey",
            L"MirrorToggleKey"
        };

        bool TryReadHotkeyObject(const winrt::Windows::Data::Json::JsonObject& obj, HotkeyValue& out)
        {
            using winrt::Windows::Data::Json::JsonValueType;
            auto target = obj;
            if (!target.HasKey(L"code") && target.HasKey(L"value"))
            {
                const auto val = target.GetNamedValue(L"value");
                if (val.ValueType() != JsonValueType::Object)
                {
                    return false;
                }
                target = val.GetObjectW();
            }

            if (!target.HasKey(L"code"))
            {
                return false;
            }
            const auto codeVal = target.GetNamedValue(L"code");
            if (codeVal.ValueType() != JsonValueType::Number)
            {
                return false;
            }
            const double codeNum = codeVal.GetNumber();
            if (!std::isfinite(codeNum) || codeNum < 0.0 || codeNum > 255.0)
            {
                return false;
            }

            auto readBool = [&target](const wchar_t* name, bool& dst) {
                if (target.HasKey(name))
                {
                    const auto v = target.GetNamedValue(name);
                    if (v.ValueType() == JsonValueType::Boolean)
                    {
                        dst = v.GetBoolean();
                    }
                }
            };

            HotkeyValue parsed{};
            readBool(L"win", parsed.win);
            readBool(L"ctrl", parsed.ctrl);
            readBool(L"alt", parsed.alt);
            readBool(L"shift", parsed.shift);
            parsed.code = static_cast<uint32_t>(codeNum);
            out = parsed;
            return true;
        }
    }

    uint32_t EncodeZoomItHotkeyDword(const HotkeyValue& hk) noexcept
    {
        if (hk.code == 0 || hk.code > 0xFFU)
        {
            return 0U;
        }
        uint32_t value = hk.code & 0xFFU;
        if (hk.ctrl)
        {
            value |= static_cast<uint32_t>(HOTKEYF_CONTROL) << 8;
        }
        if (hk.alt)
        {
            value |= static_cast<uint32_t>(HOTKEYF_ALT) << 8;
        }
        if (hk.shift)
        {
            value |= static_cast<uint32_t>(HOTKEYF_SHIFT) << 8;
        }
        if (hk.win)
        {
            value |= static_cast<uint32_t>(HOTKEYF_EXT) << 8;
        }
        return value;
    }

    std::vector<std::pair<std::wstring, uint32_t>> ParseZoomItHotkeysFromJson(std::wstring_view jsonText)
    {
        std::vector<std::pair<std::wstring, uint32_t>> result;
        if (jsonText.empty())
        {
            return result;
        }

        winrt::Windows::Data::Json::JsonObject root;
        if (!winrt::Windows::Data::Json::JsonObject::TryParse(jsonText, root))
        {
            return result;
        }

        if (!root.HasKey(L"properties"))
        {
            return result;
        }
        const auto propsVal = root.GetNamedValue(L"properties");
        if (propsVal.ValueType() != winrt::Windows::Data::Json::JsonValueType::Object)
        {
            return result;
        }
        const auto props = propsVal.GetObjectW();

        for (const wchar_t* key : kZoomItHotkeyKeys)
        {
            if (!props.HasKey(key))
            {
                continue;
            }
            const auto entryVal = props.GetNamedValue(key);
            if (entryVal.ValueType() != winrt::Windows::Data::Json::JsonValueType::Object)
            {
                continue;
            }
            HotkeyValue hk{};
            if (TryReadHotkeyObject(entryVal.GetObjectW(), hk))
            {
                result.emplace_back(key, EncodeZoomItHotkeyDword(hk));
            }
        }
        return result;
    }

    size_t SyncZoomItHotkeysJsonToRegistry(std::wstring_view jsonText, const wchar_t* registrySubKey)
    {
        if (registrySubKey == nullptr || registrySubKey[0] == L'\0')
        {
            return 0;
        }

        const auto entries = ParseZoomItHotkeysFromJson(jsonText);
        if (entries.empty())
        {
            return 0;
        }

        HKEY hKey = nullptr;
        DWORD disposition = 0;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, registrySubKey, 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &hKey, &disposition) != ERROR_SUCCESS)
        {
            return 0;
        }

        size_t written = 0;
        for (const auto& [name, dwordValue] : entries)
        {
            const DWORD val = static_cast<DWORD>(dwordValue);
            if (RegSetValueExW(hKey, name.c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val)) == ERROR_SUCCESS)
            {
                ++written;
            }
        }
        RegCloseKey(hKey);
        return written;
    }

    size_t SyncZoomItHotkeysFileToRegistry(const std::wstring& filePath)
    {
        if (filePath.empty())
        {
            return 0;
        }

        HANDLE file = CreateFileW(filePath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            return 0;
        }

        LARGE_INTEGER size{};
        std::string utf8;
        if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart < 4 * 1024 * 1024)
        {
            utf8.resize(static_cast<size_t>(size.QuadPart));
            DWORD read = 0;
            if (!ReadFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &read, nullptr))
            {
                read = 0;
            }
            utf8.resize(read);
        }
        CloseHandle(file);

        if (utf8.empty())
        {
            return 0;
        }

        // Strip UTF-8 BOM if present.
        if (utf8.size() >= 3 &&
            static_cast<unsigned char>(utf8[0]) == 0xEFU &&
            static_cast<unsigned char>(utf8[1]) == 0xBBU &&
            static_cast<unsigned char>(utf8[2]) == 0xBFU)
        {
            utf8.erase(0, 3);
        }

        const int wideLen = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        if (wideLen <= 0)
        {
            return 0;
        }
        std::wstring wide(static_cast<size_t>(wideLen), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), wideLen);
        return SyncZoomItHotkeysJsonToRegistry(wide);
    }
}
