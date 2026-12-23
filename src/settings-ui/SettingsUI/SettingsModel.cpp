#include "SettingsModel.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <utility>

namespace SettingsGui
{
    namespace
    {
        constexpr uint64_t kMaxSettingsFileBytes = 64ULL * 1024ULL * 1024ULL;

        JsonValue MakeModuleSkeleton(std::wstring_view moduleKey)
        {
            JsonValue root = JsonValue::MakeObject();
            root.SetObjectField("name", JsonValue::MakeString(WideToUtf8(moduleKey)));
            root.SetObjectField("version", JsonValue::MakeString("1.0"));
            root.SetObjectField("properties", JsonValue::MakeObject());
            return root;
        }

        JsonValue ParseOrCreateModuleRoot(std::string_view existingUtf8Json, std::wstring_view moduleKey)
        {
            JsonValue parsed;
            if (ParseJsonDocument(existingUtf8Json, parsed) && parsed.type == JsonType::Object)
            {
                JsonValue* props = parsed.FindOrCreateObjectField("properties");
                if (props != nullptr && props->type != JsonType::Object)
                {
                    *props = JsonValue::MakeObject();
                }
                return parsed;
            }
            return MakeModuleSkeleton(moduleKey);
        }

        const JsonValue* UnwrapOptionalValueField(const JsonValue& node) noexcept
        {
            if (node.type != JsonType::Object)
            {
                return &node;
            }
            return node.FindObjectField("value");
        }
    }

    std::array<ModuleSlotInfo, kGridSlotCount> BuildDefaultGridSlots()
    {
        return BuildGridSlotsFromOrder(BuildDefaultGridOrder());
    }

    std::array<ModuleSlotInfo, kGridSlotCount> BuildGridSlotsFromOrder(const GridSlots& order)
    {
        std::array<ModuleSlotInfo, kGridSlotCount> slots{};
        for (size_t i = 0; i < slots.size(); ++i)
        {
            if (order[i].empty())
            {
                continue;
            }
            const ModuleDescriptor* descriptor = FindModuleDescriptor(order[i]);
            if (descriptor == nullptr)
            {
                continue;
            }

            slots[i] = ModuleSlotInfo{
                true,
                std::wstring(descriptor->displayName),
                std::wstring(descriptor->settingsKey),
                std::wstring(descriptor->dllFileName),
                descriptor->defaultEnabled,
                false,
                descriptor->defaultEnabled,
                descriptor->atlasIndex,
                descriptor->accent
            };
        }
        return slots;
    }

    void ApplyEnabledStatesFromJson(std::array<ModuleSlotInfo, kGridSlotCount>& slots, std::string_view utf8Json)
    {
        for (auto& slot : slots)
        {
            if (slot.occupied)
            {
                slot.enabled = slot.defaultEnabled;
            }
        }

        JsonValue root;
        if (!ParseJsonDocument(utf8Json, root) || root.type != JsonType::Object)
        {
            return;
        }

        const JsonValue* enabledObj = root.FindObjectField("enabled");
        if (enabledObj == nullptr || enabledObj->type != JsonType::Object)
        {
            return;
        }

        for (auto& slot : slots)
        {
            if (!slot.occupied)
            {
                continue;
            }

            const std::string utf8Key = WideToUtf8(slot.settingsKey);
            const JsonValue* flagValue = enabledObj->FindObjectField(utf8Key);
            bool parsedBool = false;
            if (flagValue != nullptr && flagValue->TryGetBool(parsedBool))
            {
                slot.enabled = parsedBool;
            }
        }
    }

    std::string ToggleModuleInJson(std::string_view existingUtf8Json, std::wstring_view settingsKey, bool newEnabledValue)
    {
        JsonValue root = JsonValue::MakeObject();

        JsonValue parsed;
        if (ParseJsonDocument(existingUtf8Json, parsed) && parsed.type == JsonType::Object)
        {
            root = std::move(parsed);
        }

        const std::string utf8Key = WideToUtf8(settingsKey);
        root.SetAtPath({ "enabled", utf8Key }, JsonValue::MakeBool(newEnabledValue));
        return SerializeJsonDocument(root);
    }

    std::string SetColorSchemeInJson(std::string_view existingUtf8Json, Overseer::Preference preference)
    {
        JsonValue root;
        if (!ParseJsonDocument(existingUtf8Json, root) || root.type != JsonType::Object)
        {
            root = JsonValue::MakeObject();
        }
        root.SetObjectField("theme", JsonValue::MakeString(std::string(Overseer::ToString(preference))));
        return SerializeJsonDocument(root);
    }

    void RefreshBuiltStatus(std::array<ModuleSlotInfo, kGridSlotCount>& slots, const std::wstring& exeDirectory)
    {
        const std::filesystem::path baseDir(exeDirectory);
        for (auto& slot : slots)
        {
            if (!slot.occupied || slot.dllFileName.empty() || exeDirectory.empty())
            {
                slot.built = false;
                continue;
            }

            std::error_code ec;
            const std::filesystem::path dllPath = baseDir / slot.dllFileName;
            slot.built = std::filesystem::is_regular_file(dllPath, ec) && !ec;
        }
    }

    int CountBuiltModules(const std::array<ModuleSlotInfo, kGridSlotCount>& slots)
    {
        int count = 0;
        for (const auto& slot : slots)
        {
            if (slot.occupied && slot.built)
            {
                ++count;
            }
        }
        return count;
    }

    HotkeyChord ReadModuleHotkey(std::string_view utf8Json, const ShortcutRowDescriptor& row)
    {
        JsonValue root;
        if (!ParseJsonDocument(utf8Json, root) || root.type != JsonType::Object)
        {
            return row.defaultChord;
        }

        const std::string propKeyUtf8 = WideToUtf8(row.propertyKey);
        const JsonValue* propNode = root.FindAtPath({ "properties", propKeyUtf8 });
        if (propNode == nullptr)
        {
            return row.defaultChord;
        }

        HotkeyChord parsed{};
        if (TryParseHotkeyFromJson(*propNode, parsed))
        {
            return parsed;
        }
        return row.defaultChord;
    }

    std::string WriteModuleHotkeyInJson(
        std::string_view existingUtf8Json,
        std::wstring_view moduleKey,
        const ShortcutRowDescriptor& row,
        const HotkeyChord& chord)
    {
        JsonValue root = ParseOrCreateModuleRoot(existingUtf8Json, moduleKey);
        const std::string propKeyUtf8 = WideToUtf8(row.propertyKey);
        root.SetAtPath({ "properties", propKeyUtf8 }, SerializeHotkeyToJson(chord, row.wrappedInValue));
        return SerializeJsonDocument(root);
    }

    int ReadModuleIntProp(std::string_view utf8Json, const ShortcutRowDescriptor& row)
    {
        JsonValue root;
        if (!ParseJsonDocument(utf8Json, root) || root.type != JsonType::Object)
        {
            return row.defaultIntValue;
        }

        const std::string propKeyUtf8 = WideToUtf8(row.propertyKey);
        const JsonValue* propNode = root.FindAtPath({ "properties", propKeyUtf8 });
        if (propNode == nullptr)
        {
            return row.defaultIntValue;
        }

        const JsonValue* valueNode = UnwrapOptionalValueField(*propNode);
        int64_t parsed = 0;
        if (valueNode == nullptr || !valueNode->TryGetInt64(parsed))
        {
            return row.defaultIntValue;
        }
        if (parsed < std::numeric_limits<int>::min() || parsed > std::numeric_limits<int>::max())
        {
            return row.defaultIntValue;
        }
        return static_cast<int>(parsed);
    }

    std::string WriteModuleIntPropInJson(
        std::string_view existingUtf8Json,
        std::wstring_view moduleKey,
        const ShortcutRowDescriptor& row,
        int value)
    {
        JsonValue root = ParseOrCreateModuleRoot(existingUtf8Json, moduleKey);
        JsonValue payload = JsonValue::MakeInt(static_cast<int64_t>(value));
        if (row.wrappedInValue)
        {
            JsonValue wrapper = JsonValue::MakeObject();
            wrapper.SetObjectField("value", std::move(payload));
            payload = std::move(wrapper);
        }

        const std::string propKeyUtf8 = WideToUtf8(row.propertyKey);
        root.SetAtPath({ "properties", propKeyUtf8 }, std::move(payload));
        return SerializeJsonDocument(root);
    }

    bool ReadModuleBoolProp(std::string_view utf8Json, const ShortcutRowDescriptor& row)
    {
        JsonValue root;
        if (!ParseJsonDocument(utf8Json, root) || root.type != JsonType::Object)
        {
            return row.defaultBoolValue;
        }

        const std::string propKeyUtf8 = WideToUtf8(row.propertyKey);
        const JsonValue* propNode = root.FindAtPath({ "properties", propKeyUtf8 });
        if (propNode == nullptr)
        {
            return row.defaultBoolValue;
        }

        const JsonValue* valueNode = UnwrapOptionalValueField(*propNode);
        bool parsed = false;
        if (valueNode == nullptr || !valueNode->TryGetBool(parsed))
        {
            return row.defaultBoolValue;
        }
        return parsed;
    }

    std::string WriteModuleBoolPropInJson(
        std::string_view existingUtf8Json,
        std::wstring_view moduleKey,
        const ShortcutRowDescriptor& row,
        bool value)
    {
        JsonValue root = ParseOrCreateModuleRoot(existingUtf8Json, moduleKey);
        JsonValue payload = JsonValue::MakeBool(value);
        if (row.wrappedInValue)
        {
            JsonValue wrapper = JsonValue::MakeObject();
            wrapper.SetObjectField("value", std::move(payload));
            payload = std::move(wrapper);
        }

        const std::string propKeyUtf8 = WideToUtf8(row.propertyKey);
        root.SetAtPath({ "properties", propKeyUtf8 }, std::move(payload));
        return SerializeJsonDocument(root);
    }

    std::string ResetModuleShortcutsInJson(std::string_view existingUtf8Json, std::wstring_view moduleKey)
    {
        std::string json(existingUtf8Json);
        for (const ShortcutRowDescriptor& row : GetShortcutRows())
        {
            if (row.moduleKey != moduleKey)
            {
                continue;
            }
            switch (row.kind)
            {
            case ShortcutRowKind::Chord:
                json = WriteModuleHotkeyInJson(json, moduleKey, row, row.defaultChord);
                break;
            case ShortcutRowKind::Enum:
                json = WriteModuleIntPropInJson(json, moduleKey, row, row.defaultIntValue);
                break;
            case ShortcutRowKind::Bool:
                json = WriteModuleBoolPropInJson(json, moduleKey, row, row.defaultBoolValue);
                break;
            }
        }
        return json;
    }

    std::string BuildRunnerPowertoysIpcJson(std::wstring_view moduleKey, std::string_view moduleSettingsUtf8)
    {
        JsonValue moduleSettings;
        if (!ParseJsonDocument(moduleSettingsUtf8, moduleSettings) || moduleSettings.type != JsonType::Object)
        {
            moduleSettings = MakeModuleSkeleton(moduleKey);
        }

        const std::string moduleKeyUtf8 = WideToUtf8(moduleKey);
        JsonValue root = JsonValue::MakeObject();
        root.SetAtPath({ "powertoys", moduleKeyUtf8 }, std::move(moduleSettings));
        return SerializeJsonDocument(root);
    }

    std::string BuildRunnerModuleStatusIpcJson(std::wstring_view moduleKey, bool enabled)
    {
        const std::string moduleKeyUtf8 = WideToUtf8(moduleKey);
        JsonValue root = JsonValue::MakeObject();
        root.SetAtPath({ "module_status", moduleKeyUtf8 }, JsonValue::MakeBool(enabled));
        return SerializeJsonDocument(root);
    }

    bool ReadFileUtf8(const std::wstring& path, std::string& outUtf8)
    {
        outUtf8.clear();
        if (path.empty())
        {
            return false;
        }

        HANDLE fileHandle = CreateFileW(
            path.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (fileHandle == INVALID_HANDLE_VALUE)
        {
            return false;
        }

        LARGE_INTEGER fileSize{};
        if (!GetFileSizeEx(fileHandle, &fileSize) ||
            fileSize.QuadPart < 0 ||
            static_cast<uint64_t>(fileSize.QuadPart) > kMaxSettingsFileBytes)
        {
            CloseHandle(fileHandle);
            return false;
        }

        const size_t totalBytes = static_cast<size_t>(fileSize.QuadPart);
        std::string buffer;
        buffer.resize(totalBytes);

        size_t offset = 0;
        while (offset < totalBytes)
        {
            const size_t remaining = totalBytes - offset;
            const DWORD chunkSize = static_cast<DWORD>(std::min<size_t>(remaining, 1024U * 1024U));
            DWORD bytesRead = 0;
            if (!ReadFile(fileHandle, buffer.data() + offset, chunkSize, &bytesRead, nullptr))
            {
                CloseHandle(fileHandle);
                return false;
            }
            if (bytesRead == 0)
            {
                buffer.resize(offset);
                break;
            }
            offset += static_cast<size_t>(bytesRead);
        }

        CloseHandle(fileHandle);
        outUtf8 = std::move(buffer);
        return true;
    }

    bool WriteFileUtf8Atomic(const std::wstring& path, std::string_view utf8Content)
    {
        if (path.empty())
        {
            return false;
        }

        const std::filesystem::path targetPath(path);
        const std::filesystem::path parentPath = targetPath.parent_path();
        if (!parentPath.empty())
        {
            std::error_code ec;
            std::filesystem::create_directories(parentPath, ec);
            if (ec && !std::filesystem::is_directory(parentPath, ec))
            {
                return false;
            }
        }

        const std::wstring tmpPath = path + L".tmp";
        HANDLE fileHandle = CreateFileW(
            tmpPath.c_str(),
            GENERIC_WRITE,
            0,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (fileHandle == INVALID_HANDLE_VALUE)
        {
            return false;
        }

        size_t offset = 0;
        bool writeOk = true;
        while (offset < utf8Content.size())
        {
            const size_t remaining = utf8Content.size() - offset;
            const DWORD chunkSize = static_cast<DWORD>(std::min<size_t>(remaining, 1024U * 1024U));
            DWORD bytesWritten = 0;
            if (!WriteFile(fileHandle, utf8Content.data() + offset, chunkSize, &bytesWritten, nullptr) ||
                bytesWritten != chunkSize)
            {
                writeOk = false;
                break;
            }
            offset += static_cast<size_t>(bytesWritten);
        }

        if (writeOk && !FlushFileBuffers(fileHandle))
        {
            writeOk = false;
        }

        CloseHandle(fileHandle);

        if (!writeOk)
        {
            DeleteFileW(tmpPath.c_str());
            return false;
        }

        if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            DeleteFileW(tmpPath.c_str());
            return false;
        }

        return true;
    }
}
