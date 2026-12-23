#include "pch.h"

#include "ShortcutSync.h"

#include <JsonDoc.h>
#include <ModuleCatalog.h>
#include <RunnerLink.h>
#include <SettingsModel.h>

#include <common/logger/logger.h>

#include <filesystem>
#include <map>
#include <vector>

namespace mwbrt
{
    namespace
    {
        constexpr int64_t kSnapshotVersion = 1;

        std::wstring ModuleSettingsPath(const std::wstring& rootSettingsFolder, std::wstring_view moduleKey)
        {
            return (std::filesystem::path(rootSettingsFolder) / std::wstring(moduleKey) / L"settings.json").wstring();
        }

        void NotifyRunnerModuleConfig(HWND senderHwnd, std::wstring_view moduleKey, std::string_view moduleSettingsUtf8)
        {
            if (senderHwnd == nullptr || moduleSettingsUtf8.empty())
            {
                return;
            }
            HWND trayHwnd = FindWindowW(SettingsGui::kRunnerTrayWindowClassName, nullptr);
            if (trayHwnd == nullptr)
            {
                return;
            }
            const std::string ipcJson = SettingsGui::BuildRunnerPowertoysIpcJson(moduleKey, moduleSettingsUtf8);
            std::wstring wideJson = SettingsGui::Utf8ToWide(ipcJson);
            if (wideJson.empty() || wideJson.find(L'\0') != std::wstring::npos)
            {
                return;
            }
            const size_t byteLen = (wideJson.size() + 1U) * sizeof(wchar_t);
            if (byteLen == 0 || byteLen > SettingsGui::RunnerLink::kMaxCopyDataBytes)
            {
                return;
            }
            COPYDATASTRUCT cds{};
            cds.dwData = SettingsGui::RunnerLink::kCopyDataMagic;
            cds.cbData = static_cast<DWORD>(byteLen);
            cds.lpData = wideJson.data();
            DWORD_PTR result = 0;
            SendMessageTimeoutW(
                trayHwnd,
                WM_COPYDATA,
                reinterpret_cast<WPARAM>(senderHwnd),
                reinterpret_cast<LPARAM>(&cds),
                SMTO_ABORTIFHUNG | SMTO_NORMAL,
                2000,
                &result);
        }

        bool IsValidEnumValue(const SettingsGui::ShortcutRowDescriptor& row, int value) noexcept
        {
            if (row.enumOptions.empty())
            {
                return true;
            }
            for (const auto& opt : row.enumOptions)
            {
                if (opt.value == value)
                {
                    return true;
                }
            }
            return false;
        }
    }

    std::string ExportShortcutsSnapshotJson(const std::wstring& rootSettingsFolder)
    {
        using namespace SettingsGui;

        std::map<std::wstring, std::vector<const ShortcutRowDescriptor*>> byModule;
        for (const auto& row : GetShortcutRows())
        {
            byModule[std::wstring(row.moduleKey)].push_back(&row);
        }

        JsonValue shortcutsObj = JsonValue::MakeObject();
        for (const auto& [moduleKey, rows] : byModule)
        {
            std::string existingJson;
            const std::wstring path = ModuleSettingsPath(rootSettingsFolder, moduleKey);
            (void)ReadFileUtf8(path, existingJson);

            JsonValue moduleObj = JsonValue::MakeObject();
            for (const ShortcutRowDescriptor* row : rows)
            {
                const std::string propUtf8 = WideToUtf8(row->propertyKey);
                switch (row->kind)
                {
                case ShortcutRowKind::Chord:
                {
                    const HotkeyChord chord = ReadModuleHotkey(existingJson, *row);
                    JsonValue chordObj = JsonValue::MakeObject();
                    chordObj.SetObjectField("win", JsonValue::MakeBool(chord.win));
                    chordObj.SetObjectField("ctrl", JsonValue::MakeBool(chord.ctrl));
                    chordObj.SetObjectField("alt", JsonValue::MakeBool(chord.alt));
                    chordObj.SetObjectField("shift", JsonValue::MakeBool(chord.shift));
                    chordObj.SetObjectField("code", JsonValue::MakeInt(static_cast<int64_t>(chord.code)));
                    moduleObj.SetObjectField(propUtf8, std::move(chordObj));
                    break;
                }
                case ShortcutRowKind::Enum:
                {
                    const int val = ReadModuleIntProp(existingJson, *row);
                    moduleObj.SetObjectField(propUtf8, JsonValue::MakeInt(val));
                    break;
                }
                case ShortcutRowKind::Bool:
                {
                    const bool val = ReadModuleBoolProp(existingJson, *row);
                    moduleObj.SetObjectField(propUtf8, JsonValue::MakeBool(val));
                    break;
                }
                }
            }
            shortcutsObj.SetObjectField(WideToUtf8(moduleKey), std::move(moduleObj));
        }

        JsonValue root = JsonValue::MakeObject();
        root.SetObjectField("v", JsonValue::MakeInt(kSnapshotVersion));
        root.SetObjectField("shortcuts", std::move(shortcutsObj));
        return SerializeJsonDocument(root);
    }

    ShortcutApplyResult ApplyShortcutsSnapshotJson(
        const std::wstring& rootSettingsFolder,
        std::string_view snapshotJson,
        HWND notifySenderHwnd)
    {
        using namespace SettingsGui;

        ShortcutApplyResult res;
        JsonValue root;
        if (!ParseJsonDocument(snapshotJson, root) || root.type != JsonType::Object)
        {
            res.error = L"Invalid shortcut data received.";
            return res;
        }

        int64_t version = 0;
        const JsonValue* verNode = root.FindObjectField("v");
        if (verNode == nullptr || !verNode->TryGetInt64(version) || version != kSnapshotVersion)
        {
            res.error = L"Unsupported shortcut sync version.";
            return res;
        }

        const JsonValue* shortcutsNode = root.FindObjectField("shortcuts");
        if (shortcutsNode == nullptr || shortcutsNode->type != JsonType::Object)
        {
            res.error = L"Shortcut data is missing the shortcuts payload.";
            return res;
        }

        std::map<std::wstring, std::vector<const ShortcutRowDescriptor*>> byModule;
        for (const auto& row : GetShortcutRows())
        {
            byModule[std::wstring(row.moduleKey)].push_back(&row);
        }

        for (const auto& [moduleKey, rows] : byModule)
        {
            const JsonValue* modNode = shortcutsNode->FindObjectField(WideToUtf8(moduleKey));
            if (modNode == nullptr || modNode->type != JsonType::Object)
            {
                continue;
            }

            const std::wstring path = ModuleSettingsPath(rootSettingsFolder, moduleKey);
            std::string jsonContent;
            (void)ReadFileUtf8(path, jsonContent);

            size_t appliedInModule = 0;
            for (const ShortcutRowDescriptor* row : rows)
            {
                const JsonValue* propNode = modNode->FindObjectField(WideToUtf8(row->propertyKey));
                if (propNode == nullptr)
                {
                    continue;
                }

                switch (row->kind)
                {
                case ShortcutRowKind::Chord:
                {
                    if (propNode->type != JsonType::Object)
                    {
                        break;
                    }
                    HotkeyChord chord{};
                    if (const JsonValue* f = propNode->FindObjectField("win"))
                    {
                        f->TryGetBool(chord.win);
                    }
                    if (const JsonValue* f = propNode->FindObjectField("ctrl"))
                    {
                        f->TryGetBool(chord.ctrl);
                    }
                    if (const JsonValue* f = propNode->FindObjectField("alt"))
                    {
                        f->TryGetBool(chord.alt);
                    }
                    if (const JsonValue* f = propNode->FindObjectField("shift"))
                    {
                        f->TryGetBool(chord.shift);
                    }
                    int64_t code = 0;
                    if (const JsonValue* f = propNode->FindObjectField("code"); f != nullptr && f->TryGetInt64(code) && code >= 0 && code <= 255)
                    {
                        chord.code = static_cast<uint32_t>(code);
                    }
                    jsonContent = WriteModuleHotkeyInJson(jsonContent, moduleKey, *row, chord);
                    ++appliedInModule;
                    break;
                }
                case ShortcutRowKind::Enum:
                {
                    int64_t val = 0;
                    if (propNode->TryGetInt64(val) && IsValidEnumValue(*row, static_cast<int>(val)))
                    {
                        jsonContent = WriteModuleIntPropInJson(jsonContent, moduleKey, *row, static_cast<int>(val));
                        ++appliedInModule;
                    }
                    break;
                }
                case ShortcutRowKind::Bool:
                {
                    bool val = false;
                    if (propNode->TryGetBool(val))
                    {
                        jsonContent = WriteModuleBoolPropInJson(jsonContent, moduleKey, *row, val);
                        ++appliedInModule;
                    }
                    break;
                }
                }
            }

            if (appliedInModule == 0)
            {
                continue;
            }

            if (!WriteFileUtf8Atomic(path, jsonContent))
            {
                Logger::warn(L"MWB: failed writing synced shortcuts to {}", path);
                res.error = L"Failed to save shortcuts for " + moduleKey + L".";
                return res;
            }

            NotifyRunnerModuleConfig(notifySenderHwnd, moduleKey, jsonContent);
            res.shortcutsApplied += appliedInModule;
            ++res.modulesUpdated;
        }

        res.ok = true;
        return res;
    }
}
