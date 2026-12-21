#pragma once

#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace SettingsGui
{
    enum class JsonType
    {
        Null,
        Bool,
        Number,
        String,
        Array,
        Object
    };

    struct JsonValue
    {
        JsonType type = JsonType::Null;
        bool boolValue = false;
        std::string rawNumber;
        std::string stringValue;
        std::vector<JsonValue> arrayValue;
        std::vector<std::pair<std::string, JsonValue>> objectValue;

        static JsonValue MakeNull() noexcept;
        static JsonValue MakeBool(bool value) noexcept;
        static JsonValue MakeNumber(std::string raw);
        static JsonValue MakeInt(int64_t value);
        static JsonValue MakeDouble(double value);
        static JsonValue MakeString(std::string str);
        static JsonValue MakeArray() noexcept;
        static JsonValue MakeObject() noexcept;

        const JsonValue* FindObjectField(std::string_view key) const noexcept;
        JsonValue* FindOrCreateObjectField(std::string_view key);
        void SetObjectField(std::string_view key, JsonValue val);

        const JsonValue* FindAtPath(std::initializer_list<std::string_view> path) const noexcept;
        void SetAtPath(std::initializer_list<std::string_view> path, JsonValue val);

        bool TryGetBool(bool& outValue) const noexcept;
        bool TryGetInt64(int64_t& outValue) const noexcept;
        bool TryGetDouble(double& outValue) const noexcept;
        bool TryGetString(std::string& outValue) const;
    };

    std::string_view StripUtf8Bom(std::string_view input) noexcept;
    bool ParseJsonDocument(std::string_view utf8Json, JsonValue& outRoot);
    std::string SerializeJsonDocument(const JsonValue& root);
    std::string WideToUtf8(std::wstring_view wide);
    std::wstring Utf8ToWide(std::string_view utf8);
}
