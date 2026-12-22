#pragma once

#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>

namespace SettingsGui
{
    inline constexpr std::string_view kLocaleEnglish = "en-US";
    inline constexpr std::string_view kLocaleKorean = "ko-KR";

    // Transparent hash/equal for zero-allocation string_view lookups in unordered_map.
    struct TransparentStringHash
    {
        using is_transparent = void;
        size_t operator()(std::string_view sv) const noexcept
        {
            return std::hash<std::string_view>{}(sv);
        }
        size_t operator()(const std::string& s) const noexcept
        {
            return std::hash<std::string_view>{}(s);
        }
    };

    struct TransparentStringEqual
    {
        using is_transparent = void;
        bool operator()(std::string_view a, std::string_view b) const noexcept
        {
            return a == b;
        }
    };

    // Original PowerToys configuration compatibility:
    // Reads/writes "%LOCALAPPDATA%\Microsoft\PowerToys\language.json" -> { "language": "" | "en-US" | "ko-KR" }.
    std::string ReadLanguagePreference(const std::wstring& rootSettingsFolder);
    bool WriteLanguagePreference(const std::wstring& rootSettingsFolder, std::string_view preferredLangTag);

    // Resolves preferred language tag ("" = system default) against a Windows LANGID
    // to one of the supported locales ("en-US" or "ko-KR").
    std::string ResolveEffectiveLocale(std::string_view preferredLangTag, unsigned short systemUiLangId);

    // Queries the current user's Windows UI language and resolves the effective locale.
    std::string ResolveCurrentUserLocale(std::string_view preferredLangTag);

    class LocalizationTable
    {
    public:
        bool LoadFromJson(
            std::string_view fallbackEnJson,
            std::string_view activeLocaleJson,
            std::string activeLocaleTag);

        bool LoadFromDirectory(
            const std::wstring& i18nDirectory,
            std::string_view effectiveLocaleTag,
            std::string_view embeddedFallbackEnJson = {});

        // Zero-allocation UTF-8 lookup suitable for ImGui::TextUnformatted / MenuItem / Button.
        // Falls back to fallback en-US, then returns fallbackDefault (or key if null).
        const char* Get(std::string_view key, const char* fallbackDefault = nullptr) const noexcept;

        // Replaces {0}, {1}, ... placeholders safely for any language word order.
        std::string Format(std::string_view key, std::initializer_list<std::string_view> args) const;

        // Returns "<translated>###<imguiId>" so ImGui widget/popup IDs stay stable across live language switches.
        std::string Label(std::string_view key, std::string_view imguiId) const;

        const std::string& ActiveLocale() const noexcept { return m_activeLocale; }
        size_t EntryCount() const noexcept { return m_strings.size(); }

    private:
        std::string m_activeLocale = std::string(kLocaleEnglish);
        std::unordered_map<std::string, std::string, TransparentStringHash, TransparentStringEqual> m_strings;
    };
}
