#include "Settings.h"
#include "Common.h"

#include <Windows.h>
#include <ShlObj.h>

#include "../../../common/SettingsAPI/settings_root.h"

#include <climits>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

namespace mwb
{
    HotkeySettings HotkeySettings::WinCtrlAlt(int code)
    {
        HotkeySettings h;
        h.win = true;
        h.ctrl = true;
        h.alt = true;
        h.code = code;
        return h;
    }

    HotkeySettings HotkeySettings::CtrlAlt(int code)
    {
        HotkeySettings h;
        h.ctrl = true;
        h.alt = true;
        h.code = code;
        return h;
    }

    SwitchMachineShortcuts DefaultSwitchMachineShortcuts(int firstVk)
    {
        SwitchMachineShortcuts out{};
        if (firstVk <= 0 || firstVk + static_cast<int>(SwitchMachineShortcutCount) - 1 > 0xFF)
        {
            return out;
        }
        for (size_t i = 0; i < out.size(); ++i)
        {
            out[i] = HotkeySettings::CtrlAlt(firstVk + static_cast<int>(i));
        }
        return out;
    }

    std::string SwitchMachineShortcutKey(size_t index)
    {
        return "SwitchToMachine" + std::to_string(index + 1) + "Shortcut";
    }

    HotkeySettings HotkeySettings::FromLegacyVk(int64_t vk)
    {
        HotkeySettings h;
        if (vk >= 0x41 && vk <= 0x5A)
        {
            h.ctrl = true;
            h.alt = true;
            h.code = static_cast<int>(vk);
        }
        return h;
    }

    namespace
    {
        using json::Value;

        constexpr const char* LegacyHotkeyKeys[] = { "HotKeyToggleEasyMouse", "HotKeyLockMachine", "HotKeyReconnect", "HotKeySwitch2AllPC" };

        std::wstring W(const std::string& s)
        {
            auto w = Utf8ToWide(s);
            return w ? *w : std::wstring{};
        }

        std::string U(std::wstring_view s)
        {
            return WideToUtf8(s);
        }

        const Value* Inner(const Value* props, std::string_view key)
        {
            const Value* v = props ? props->Find(key) : nullptr;
            if (v && v->IsObject())
                return v->Find("value");
            return v; // tolerate unwrapped scalars
        }

        bool ReadBool(const Value* props, std::string_view key, bool def)
        {
            const Value* v = Inner(props, key);
            return v && v->IsBool() ? v->AsBool() : def;
        }

        int64_t ReadInt64(const Value* props, std::string_view key, int64_t def)
        {
            const Value* v = Inner(props, key);
            if (!v)
                return def;
            auto i = v->AsInt();
            return i ? *i : def;
        }

        int ReadInt(const Value* props, std::string_view key, int def)
        {
            const int64_t v = ReadInt64(props, key, def);
            return (v < INT_MIN || v > INT_MAX) ? def : static_cast<int>(v);
        }

        std::wstring ReadString(const Value* props, std::string_view key, std::wstring_view def)
        {
            const Value* v = Inner(props, key);
            return v && v->IsString() ? W(v->AsString()) : std::wstring(def);
        }

        std::vector<std::wstring> ReadStringArray(const Value* v)
        {
            std::vector<std::wstring> out;
            if (!v || !v->IsArray())
                return out;
            for (const auto& e : v->AsArray())
                out.push_back(e.IsString() ? W(e.AsString()) : std::wstring{});
            return out;
        }

        HotkeySettings ReadHotkey(const Value* props, std::string_view key, const HotkeySettings& def)
        {
            const Value* v = props ? props->Find(key) : nullptr;
            if (!v || !v->IsObject())
                return def;
            if (const Value* inner = v->Find("value"); inner && inner->IsObject())
                v = inner;
            HotkeySettings h = def;
            auto b = [&](const char* name, bool& field) {
                if (const Value* f = v->Find(name); f && f->IsBool())
                    field = f->AsBool();
            };
            b("win", h.win);
            b("ctrl", h.ctrl);
            b("alt", h.alt);
            b("shift", h.shift);
            if (const Value* c = v->Find("code"))
            {
                auto i = c->AsInt();
                if (i && *i >= 0 && *i <= 0xFFFF)
                    h.code = static_cast<int>(*i);
            }
            // "key" is a display string only; it is recomputed on write.
            h.key.clear();
            return h;
        }

        std::wstring KeyDisplay(int code)
        {
            if ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9'))
                return std::wstring(1, static_cast<wchar_t>(code));
            if (code >= 0x70 && code <= 0x87)
                return L"F" + std::to_wstring(code - 0x70 + 1);
            switch (code)
            {
            case VK_SPACE: return L"Space";
            case VK_TAB: return L"Tab";
            case VK_LEFT: return L"Left";
            case VK_UP: return L"Up";
            case VK_RIGHT: return L"Right";
            case VK_DOWN: return L"Down";
            case VK_OEM_1: return L";";
            case VK_OEM_PLUS: return L"=";
            case VK_OEM_COMMA: return L",";
            case VK_OEM_MINUS: return L"-";
            case VK_OEM_PERIOD: return L".";
            case VK_OEM_2: return L"/";
            case VK_OEM_3: return L"`";
            case VK_OEM_4: return L"[";
            case VK_OEM_5: return L"\\";
            case VK_OEM_6: return L"]";
            case VK_OEM_7: return L"'";
            default: return {};
            }
        }

        Value Wrap(Value v)
        {
            Value o{ json::Object{} };
            o.Set("value", std::move(v));
            return o;
        }

        Value HotkeyJson(const HotkeySettings& h)
        {
            Value o{ json::Object{} };
            o.Set("win", h.win);
            o.Set("ctrl", h.ctrl);
            o.Set("alt", h.alt);
            o.Set("shift", h.shift);
            o.Set("code", h.code);
            o.Set("key", U(h.key.empty() ? KeyDisplay(h.code) : h.key));
            return o;
        }

        Value StringArray(const std::vector<std::wstring>& items)
        {
            json::Array a;
            for (const auto& s : items)
                a.emplace_back(U(s));
            return Value(std::move(a));
        }
    }

    std::wstring SettingsStore::DefaultPath()
    {
        PWSTR raw = nullptr;
        std::wstring path;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)) && raw)
            path = raw;
        if (raw)
            CoTaskMemFree(raw);
        return path + L"\\" + PTSettingsHelper::settings_root_folder + L"\\MouseWithoutBorders\\settings.json";
    }

    SettingsStore SettingsStore::LoadFromJson(std::string_view utf8Json)
    {
        SettingsStore store;
        try
        {
            auto doc = json::Parse(utf8Json);
            if (!doc || !doc->IsObject())
                return store;
            store.m_document = std::move(*doc);
            const Value* props = store.m_document.Find("properties");
            if (props && !props->IsObject())
                props = nullptr;

            MwbSettings& s = store.settings;
            const MwbSettings d;
            s.securityKey = ReadString(props, "SecurityKey", d.securityKey);
            s.useService = false; // forced false in tailored
            s.allowNonConsoleSessions = ReadBool(props, "AllowNonConsoleSessions", d.allowNonConsoleSessions);
            s.showOriginalUI = ReadBool(props, "ShowOriginalUI", d.showOriginalUI);
            s.wrapMouse = ReadBool(props, "WrapMouse", d.wrapMouse);
            s.shareClipboard = ReadBool(props, "ShareClipboard", d.shareClipboard);
            s.transferFile = ReadBool(props, "TransferFile", d.transferFile);
            s.hideMouseAtScreenEdge = ReadBool(props, "HideMouseAtScreenEdge", d.hideMouseAtScreenEdge);
            s.drawMouseCursor = ReadBool(props, "DrawMouseCursor", d.drawMouseCursor);
            s.validateRemoteMachineIP = ReadBool(props, "ValidateRemoteMachineIP", d.validateRemoteMachineIP);
            s.sameSubnetOnly = ReadBool(props, "SameSubnetOnly", d.sameSubnetOnly);
            s.blockScreenSaverOnOtherMachines = ReadBool(props, "BlockScreenSaverOnOtherMachines", d.blockScreenSaverOnOtherMachines);
            s.moveMouseRelatively = ReadBool(props, "MoveMouseRelatively", d.moveMouseRelatively);
            s.blockMouseAtScreenCorners = ReadBool(props, "BlockMouseAtScreenCorners", d.blockMouseAtScreenCorners);
            s.showClipboardAndNetworkStatusMessages = ReadBool(props, "ShowClipboardAndNetworkStatusMessages", d.showClipboardAndNetworkStatusMessages);
            s.machineMatrixString = ReadStringArray(Inner(props, "MachineMatrixString"));
            s.machinePool = ReadString(props, "MachinePool", d.machinePool);
            s.matrixOneRow = ReadBool(props, "MatrixOneRow", d.matrixOneRow);
            s.easyMouse = ReadInt(props, "EasyMouse", d.easyMouse);
            if (s.easyMouse < 0 || s.easyMouse > 3)
                s.easyMouse = d.easyMouse;
            s.disableEasyMouseWhenForegroundWindowIsFullscreen = ReadBool(props, "DisableEasyMouseWhenForegroundWindowIsFullscreen", d.disableEasyMouseWhenForegroundWindowIsFullscreen);
            s.easyMouseFullscreenSwitchBlockExcludedApps = ReadStringArray(Inner(props, "EasyMouseFullscreenSwitchBlockExcludedApps"));
            s.machineId = ReadInt64(props, "MachineID", d.machineId);
            s.lastX = ReadInt64(props, "LastX", d.lastX);
            s.lastY = ReadInt64(props, "LastY", d.lastY);
            s.packageId = ReadInt64(props, "PackageID", d.packageId);
            s.firstRun = ReadBool(props, "FirstRun", d.firstRun);
            s.hotKeySwitchMachine = ReadInt(props, "HotKeySwitchMachine", d.hotKeySwitchMachine);
            s.toggleEasyMouseShortcut = ReadHotkey(props, "ToggleEasyMouseShortcut", d.toggleEasyMouseShortcut);
            s.lockMachineShortcut = ReadHotkey(props, "LockMachineShortcut", d.lockMachineShortcut);
            s.reconnectShortcut = ReadHotkey(props, "ReconnectShortcut", d.reconnectShortcut);
            s.switch2AllPCShortcut = ReadHotkey(props, "Switch2AllPCShortcut", d.switch2AllPCShortcut);
            s.cycleMachineShortcut = ReadHotkey(props, "CycleMachineShortcut", d.cycleMachineShortcut);
            const auto switchDefaults = DefaultSwitchMachineShortcuts(s.hotKeySwitchMachine);
            for (size_t i = 0; i < s.switchMachineShortcuts.size(); ++i)
            {
                s.switchMachineShortcuts[i] = ReadHotkey(props, SwitchMachineShortcutKey(i), switchDefaults[i]);
            }
            s.tcpPort = ReadInt(props, "TCPPort", d.tcpPort);
            if (s.tcpPort <= 0 || s.tcpPort >= 65535)
                s.tcpPort = d.tcpPort;
            s.drawMouseEx = ReadBool(props, "DrawMouseEx", d.drawMouseEx);
            s.name2IP = ReadString(props, "Name2IP", d.name2IP);
            s.firstCtrlShiftS = ReadBool(props, "FirstCtrlShiftS", d.firstCtrlShiftS);
            s.deviceID = ReadString(props, "DeviceID", d.deviceID);

            // Legacy hotkey migration.
            const Value* version = store.m_document.Find("version");
            const bool legacyVersion = version && version->IsString() && version->AsString() == "1.0";
            HotkeySettings* targets[] = { &s.toggleEasyMouseShortcut, &s.lockMachineShortcut, &s.reconnectShortcut, &s.switch2AllPCShortcut };
            for (size_t i = 0; i < std::size(LegacyHotkeyKeys); ++i)
            {
                const Value* legacy = props ? props->Find(LegacyHotkeyKeys[i]) : nullptr;
                if (!legacy)
                    continue;
                store.migratedFromLegacy = true;
                const Value* inner = Inner(props, LegacyHotkeyKeys[i]);
                const auto vk = inner ? inner->AsInt() : std::nullopt;
                *targets[i] = HotkeySettings::FromLegacyVk(vk ? *vk : 0);
            }
            if (legacyVersion)
                store.migratedFromLegacy = true;
        }
        catch (...)
        {
            store = SettingsStore{};
        }
        return store;
    }

    SettingsStore SettingsStore::LoadFromFile(const std::wstring& path)
    {
        try
        {
            HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f == INVALID_HANDLE_VALUE)
                return SettingsStore{};
            LARGE_INTEGER size{};
            std::string content;
            if (GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart < 16 * 1024 * 1024)
            {
                content.resize(static_cast<size_t>(size.QuadPart));
                DWORD read = 0;
                if (!ReadFile(f, content.data(), static_cast<DWORD>(content.size()), &read, nullptr))
                    read = 0;
                content.resize(read);
            }
            CloseHandle(f);
            SettingsStore s = LoadFromJson(content);
            s.loadedFromFile = true;
            return s;
        }
        catch (...)
        {
            return SettingsStore{};
        }
    }

    std::string SettingsStore::ToJson() const
    {
        Value doc = m_document.IsObject() ? m_document : Value(json::Object{});
        doc.Set("name", std::string(ModuleName));
        doc.Set("version", std::string(CurrentVersion));
        Value props{ json::Object{} };
        if (const Value* existing = doc.Find("properties"); existing && existing->IsObject())
            props = *existing;

        const MwbSettings& s = settings;
        props.Set("SecurityKey", Wrap(U(s.securityKey)));
        props.Set("UseService", Wrap(false));
        props.Set("AllowNonConsoleSessions", Wrap(s.allowNonConsoleSessions));
        props.Set("ShowOriginalUI", Wrap(s.showOriginalUI));
        props.Set("WrapMouse", Wrap(s.wrapMouse));
        props.Set("ShareClipboard", Wrap(s.shareClipboard));
        props.Set("TransferFile", Wrap(s.transferFile));
        props.Set("HideMouseAtScreenEdge", Wrap(s.hideMouseAtScreenEdge));
        props.Set("DrawMouseCursor", Wrap(s.drawMouseCursor));
        props.Set("ValidateRemoteMachineIP", Wrap(s.validateRemoteMachineIP));
        props.Set("SameSubnetOnly", Wrap(s.sameSubnetOnly));
        props.Set("BlockScreenSaverOnOtherMachines", Wrap(s.blockScreenSaverOnOtherMachines));
        props.Set("MoveMouseRelatively", Wrap(s.moveMouseRelatively));
        props.Set("BlockMouseAtScreenCorners", Wrap(s.blockMouseAtScreenCorners));
        props.Set("ShowClipboardAndNetworkStatusMessages", Wrap(s.showClipboardAndNetworkStatusMessages));
        props.Set("MachineMatrixString", StringArray(s.machineMatrixString));
        props.Set("MachinePool", Wrap(U(s.machinePool)));
        props.Set("MatrixOneRow", Wrap(s.matrixOneRow));
        props.Set("EasyMouse", Wrap(s.easyMouse));
        props.Set("DisableEasyMouseWhenForegroundWindowIsFullscreen", Wrap(s.disableEasyMouseWhenForegroundWindowIsFullscreen));
        props.Set("EasyMouseFullscreenSwitchBlockExcludedApps", Wrap(StringArray(s.easyMouseFullscreenSwitchBlockExcludedApps)));
        props.Set("MachineID", Wrap(s.machineId));
        props.Set("LastX", Wrap(s.lastX));
        props.Set("LastY", Wrap(s.lastY));
        props.Set("PackageID", Wrap(s.packageId));
        props.Set("FirstRun", Wrap(s.firstRun));
        props.Set("HotKeySwitchMachine", Wrap(s.hotKeySwitchMachine));
        props.Set("ToggleEasyMouseShortcut", HotkeyJson(s.toggleEasyMouseShortcut));
        props.Set("LockMachineShortcut", HotkeyJson(s.lockMachineShortcut));
        props.Set("ReconnectShortcut", HotkeyJson(s.reconnectShortcut));
        props.Set("Switch2AllPCShortcut", HotkeyJson(s.switch2AllPCShortcut));
        props.Set("CycleMachineShortcut", HotkeyJson(s.cycleMachineShortcut));
        for (size_t i = 0; i < s.switchMachineShortcuts.size(); ++i)
        {
            props.Set(SwitchMachineShortcutKey(i), HotkeyJson(s.switchMachineShortcuts[i]));
        }
        props.Set("TCPPort", Wrap(s.tcpPort));
        props.Set("DrawMouseEx", Wrap(s.drawMouseEx));
        props.Set("Name2IP", Wrap(U(s.name2IP)));
        props.Set("FirstCtrlShiftS", Wrap(s.firstCtrlShiftS));
        props.Set("DeviceID", Wrap(U(s.deviceID)));
        for (const char* legacy : LegacyHotkeyKeys)
            props.Remove(legacy);
        doc.Set("properties", std::move(props));
        return json::Serialize(doc, true);
    }

    bool SettingsStore::SaveToFile(const std::wstring& path) const
    {
        try
        {
            const size_t slash = path.find_last_of(L"\\/");
            if (slash != std::wstring::npos)
            {
                const std::wstring dir = path.substr(0, slash);
                SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
            }
            const std::string content = ToJson();
            const std::wstring temp = path + L".tmp";
            HANDLE f = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f == INVALID_HANDLE_VALUE)
                return false;
            DWORD written = 0;
            const bool ok = WriteFile(f, content.data(), static_cast<DWORD>(content.size()), &written, nullptr) && written == content.size() && FlushFileBuffers(f);
            CloseHandle(f);
            if (!ok || !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                DeleteFileW(temp.c_str());
                return false;
            }
            return true;
        }
        catch (...)
        {
            return false;
        }
    }
}
