#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

#include "PeekSettings.h"

#include <common/SettingsAPI/settings_root.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>

#include <cmath>
#include <fstream>
#include <sstream>

namespace peek
{
    namespace
    {
        using winrt::Windows::Data::Json::IJsonValue;
        using winrt::Windows::Data::Json::JsonObject;
        using winrt::Windows::Data::Json::JsonValue;
        using winrt::Windows::Data::Json::JsonValueType;

        bool TryReadBool(const JsonObject& props, const wchar_t* key, bool& out)
        {
            if (!props.HasKey(key))
            {
                return false;
            }
            IJsonValue val = props.GetNamedValue(key);
            if (val.ValueType() == JsonValueType::Object)
            {
                const JsonObject obj = val.GetObjectW();
                if (obj.HasKey(L"value"))
                {
                    val = obj.GetNamedValue(L"value");
                }
            }
            if (val.ValueType() == JsonValueType::Boolean)
            {
                out = val.GetBoolean();
                return true;
            }
            return false;
        }

        bool TryReadHotkey(const JsonObject& props, const wchar_t* key, HotkeyConfig& out)
        {
            if (!props.HasKey(key))
            {
                return false;
            }
            IJsonValue val = props.GetNamedValue(key);
            if (val.ValueType() != JsonValueType::Object)
            {
                return false;
            }
            JsonObject obj = val.GetObjectW();
            if (!obj.HasKey(L"code") && obj.HasKey(L"value") && obj.GetNamedValue(L"value").ValueType() == JsonValueType::Object)
            {
                obj = obj.GetNamedObject(L"value");
            }
            if (!obj.HasKey(L"code"))
            {
                return false;
            }
            const IJsonValue codeVal = obj.GetNamedValue(L"code");
            if (codeVal.ValueType() != JsonValueType::Number)
            {
                return false;
            }
            const double num = codeVal.GetNumber();
            if (!std::isfinite(num) || num < 0.0 || num > 255.0)
            {
                return false;
            }
            HotkeyConfig cfg{};
            cfg.ctrl = false;
            auto readB = [&obj](const wchar_t* k, bool& dst) {
                if (obj.HasKey(k) && obj.GetNamedValue(k).ValueType() == JsonValueType::Boolean)
                {
                    dst = obj.GetNamedBoolean(k);
                }
            };
            readB(L"win", cfg.win);
            readB(L"ctrl", cfg.ctrl);
            readB(L"alt", cfg.alt);
            readB(L"shift", cfg.shift);
            cfg.code = static_cast<uint32_t>(num);
            out = cfg;
            return true;
        }

        void SetBoolPreservingWrap(JsonObject& props, const wchar_t* key, bool value)
        {
            if (props.HasKey(key) && props.GetNamedValue(key).ValueType() == JsonValueType::Object)
            {
                JsonObject inner = props.GetNamedObject(key);
                if (inner.HasKey(L"value"))
                {
                    inner.SetNamedValue(L"value", JsonValue::CreateBooleanValue(value));
                    props.SetNamedValue(key, inner);
                    return;
                }
            }
            props.SetNamedValue(key, JsonValue::CreateBooleanValue(value));
        }

        void SetHotkeyPreservingWrap(JsonObject& props, const wchar_t* key, const HotkeyConfig& cfg)
        {
            JsonObject hk;
            hk.SetNamedValue(L"win", JsonValue::CreateBooleanValue(cfg.win));
            hk.SetNamedValue(L"ctrl", JsonValue::CreateBooleanValue(cfg.ctrl));
            hk.SetNamedValue(L"alt", JsonValue::CreateBooleanValue(cfg.alt));
            hk.SetNamedValue(L"shift", JsonValue::CreateBooleanValue(cfg.shift));
            hk.SetNamedValue(L"code", JsonValue::CreateNumberValue(static_cast<double>(cfg.code)));
            hk.SetNamedValue(L"key", JsonValue::CreateStringValue(L""));

            if (props.HasKey(key) && props.GetNamedValue(key).ValueType() == JsonValueType::Object)
            {
                JsonObject existing = props.GetNamedObject(key);
                if (!existing.HasKey(L"code") && existing.HasKey(L"value") && existing.GetNamedValue(L"value").ValueType() == JsonValueType::Object)
                {
                    existing.SetNamedValue(L"value", hk);
                    props.SetNamedValue(key, existing);
                    return;
                }
                if (existing.HasKey(L"key") && existing.GetNamedValue(L"key").ValueType() == JsonValueType::String)
                {
                    hk.SetNamedValue(L"key", existing.GetNamedValue(L"key"));
                }
            }
            props.SetNamedValue(key, hk);
        }

        std::wstring Utf8ToWide(std::string_view s)
        {
            if (s.empty()) return {};
            const int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
            if (len <= 0) return {};
            std::wstring out(static_cast<size_t>(len), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
            return out;
        }

        std::string WideToUtf8(std::wstring_view w)
        {
            if (w.empty()) return {};
            const int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
            if (len <= 0) return {};
            std::string out(static_cast<size_t>(len), '\0');
            WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
            return out;
        }
    }

    std::filesystem::path GetDefaultSettingsPath()
    {
        PWSTR localAppData = nullptr;
        std::filesystem::path base;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData != nullptr)
        {
            base = localAppData;
            CoTaskMemFree(localAppData);
        }
        else
        {
            wchar_t envBuf[MAX_PATH]{};
            const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", envBuf, ARRAYSIZE(envBuf));
            if (n > 0 && n < ARRAYSIZE(envBuf))
            {
                base = envBuf;
            }
        }
        return base / PTSettingsHelper::settings_root_folder / L"Peek" / L"settings.json";
    }

    PeekSettings ParseSettingsJson(std::wstring_view jsonText)
    {
        PeekSettings out;
        out.rawJson.assign(jsonText);
        if (jsonText.empty())
        {
            return out;
        }
        JsonObject root;
        if (!JsonObject::TryParse(winrt::hstring(jsonText), root))
        {
            return out;
        }
        if (!root.HasKey(L"properties") || root.GetNamedValue(L"properties").ValueType() != JsonValueType::Object)
        {
            return out;
        }
        const JsonObject props = root.GetNamedObject(L"properties");
        TryReadBool(props, L"AlwaysOnTop", out.alwaysOnTop);
        TryReadBool(props, L"ShowTaskbarIcon", out.showTaskbarIcon);
        TryReadBool(props, L"CloseAfterLosingFocus", out.closeAfterLosingFocus);
        TryReadBool(props, L"ConfirmFileDelete", out.confirmFileDelete);
        TryReadBool(props, L"ShowFilePreviewTooltip", out.showFilePreviewTooltip);
        TryReadHotkey(props, L"ActivationShortcut", out.activationShortcut);
        return out;
    }

    std::wstring SerializeSettingsJson(const PeekSettings& settings)
    {
        JsonObject root;
        if (!settings.rawJson.empty())
        {
            JsonObject::TryParse(winrt::hstring(settings.rawJson), root);
        }
        if (!root.HasKey(L"name"))
        {
            root.SetNamedValue(L"name", JsonValue::CreateStringValue(L"Peek"));
        }
        if (!root.HasKey(L"version"))
        {
            root.SetNamedValue(L"version", JsonValue::CreateStringValue(L"0.0.1"));
        }

        JsonObject props;
        if (root.HasKey(L"properties") && root.GetNamedValue(L"properties").ValueType() == JsonValueType::Object)
        {
            props = root.GetNamedObject(L"properties");
        }

        SetBoolPreservingWrap(props, L"AlwaysOnTop", settings.alwaysOnTop);
        SetBoolPreservingWrap(props, L"ShowTaskbarIcon", settings.showTaskbarIcon);
        SetBoolPreservingWrap(props, L"CloseAfterLosingFocus", settings.closeAfterLosingFocus);
        SetBoolPreservingWrap(props, L"ConfirmFileDelete", settings.confirmFileDelete);
        SetBoolPreservingWrap(props, L"ShowFilePreviewTooltip", settings.showFilePreviewTooltip);
        SetHotkeyPreservingWrap(props, L"ActivationShortcut", settings.activationShortcut);

        root.SetNamedValue(L"properties", props);
        return std::wstring(root.Stringify());
    }

    PeekSettings LoadSettings(const std::filesystem::path& path)
    {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs)
        {
            return PeekSettings{};
        }
        std::ostringstream oss;
        oss << ifs.rdbuf();
        std::string utf8 = oss.str();
        if (utf8.size() >= 3 && static_cast<unsigned char>(utf8[0]) == 0xEF &&
            static_cast<unsigned char>(utf8[1]) == 0xBB && static_cast<unsigned char>(utf8[2]) == 0xBF)
        {
            utf8.erase(0, 3);
        }
        return ParseSettingsJson(Utf8ToWide(utf8));
    }

    bool SaveSettings(const std::filesystem::path& path, const PeekSettings& settings)
    {
        std::error_code ec;
        if (path.has_parent_path())
        {
            std::filesystem::create_directories(path.parent_path(), ec);
        }
        const std::string utf8 = WideToUtf8(SerializeSettingsJson(settings));
        const std::filesystem::path tmp = path.wstring() + L".tmp";
        {
            std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
            if (!ofs)
            {
                return false;
            }
            ofs.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
            if (!ofs.good())
            {
                return false;
            }
        }
        std::filesystem::rename(tmp, path, ec);
        if (ec)
        {
            ec.clear();
            std::filesystem::remove(path, ec);
            ec.clear();
            std::filesystem::rename(tmp, path, ec);
            if (ec)
            {
                std::filesystem::remove(tmp, ec);
                return false;
            }
        }
        return true;
    }
}
