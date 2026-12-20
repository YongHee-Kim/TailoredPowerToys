#pragma once

// Minimal in-house JSON DOM (order-preserving objects) used by the settings model.
// Strings are UTF-8 internally; parse is strict RFC 8259 with a depth limit.

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mwb::json
{
    class Value;
    using Array = std::vector<Value>;
    using Object = std::vector<std::pair<std::string, Value>>;

    enum class Kind
    {
        Null,
        Bool,
        Number,
        String,
        Array,
        Object,
    };

    class Value
    {
    public:
        Value() = default;
        Value(const Value& other);
        Value& operator=(const Value& other);
        Value(Value&&) noexcept = default;
        Value& operator=(Value&&) noexcept = default;
        ~Value() = default;
        Value(std::nullptr_t) {}
        Value(bool b) : m_kind(Kind::Bool), m_bool(b) {}
        Value(int64_t n) : m_kind(Kind::Number), m_num(static_cast<double>(n)), m_int(n), m_isInt(true) {}
        Value(int n) : Value(static_cast<int64_t>(n)) {}
        Value(double d) : m_kind(Kind::Number), m_num(d) {}
        Value(std::string s) : m_kind(Kind::String), m_str(std::move(s)) {}
        Value(const char* s) : Value(std::string(s)) {}
        Value(Array a) : m_kind(Kind::Array), m_arr(std::make_unique<Array>(std::move(a))) {}
        Value(Object o) : m_kind(Kind::Object), m_obj(std::make_unique<Object>(std::move(o))) {}

        Kind GetKind() const noexcept { return m_kind; }
        bool IsNull() const noexcept { return m_kind == Kind::Null; }
        bool IsBool() const noexcept { return m_kind == Kind::Bool; }
        bool IsNumber() const noexcept { return m_kind == Kind::Number; }
        bool IsString() const noexcept { return m_kind == Kind::String; }
        bool IsArray() const noexcept { return m_kind == Kind::Array; }
        bool IsObject() const noexcept { return m_kind == Kind::Object; }

        bool AsBool() const noexcept { return m_bool; }
        double AsDouble() const noexcept { return m_num; }
        // Integer value if the number is integral and fits in int64.
        std::optional<int64_t> AsInt() const noexcept;
        const std::string& AsString() const noexcept { return m_str; }
        const Array& AsArray() const;
        Array& AsArray();
        const Object& AsObject() const;
        Object& AsObject();

        // Object helpers (no-ops / nullptr when not an object).
        const Value* Find(std::string_view key) const;
        Value* Find(std::string_view key);
        void Set(std::string_view key, Value v); // converts to object if needed; replaces in place
        bool Remove(std::string_view key);

    private:
        Kind m_kind = Kind::Null;
        bool m_bool = false;
        double m_num = 0;
        int64_t m_int = 0;
        bool m_isInt = false;
        std::string m_str;
        std::unique_ptr<Array> m_arr;
        std::unique_ptr<Object> m_obj;
    };

    // Returns nullopt on syntax error.
    std::optional<Value> Parse(std::string_view text);
    std::string Serialize(const Value& v, bool pretty = false);
}
