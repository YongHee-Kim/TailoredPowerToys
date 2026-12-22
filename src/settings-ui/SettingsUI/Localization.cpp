#include "Localization.h"
#include "JsonDoc.h"
#include "SettingsModel.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <vector>

namespace SettingsGui
{
    namespace
    {
        std::string ToLowerAscii(std::string_view input)
        {
            std::string out;
            out.reserve(input.size());
            for (const unsigned char ch : input)
            {
                out.push_back(static_cast<char>(std::tolower(ch)));
            }
            return out;
        }

        bool StartsWithInsensitive(std::string_view text, std::string_view prefix)
        {
            if (prefix.size() > text.size())
            {
                return false;
            }
            for (size_t i = 0; i < prefix.size(); ++i)
            {
                if (std::tolower(static_cast<unsigned char>(text[i])) !=
                    std::tolower(static_cast<unsigned char>(prefix[i])))
                {
                    return false;
                }
            }
            return true;
        }

        bool MergeFlatStringObject(
            std::string_view jsonUtf8,
            std::unordered_map<std::string, std::string, TransparentStringHash, TransparentStringEqual>& dest)
        {
            if (jsonUtf8.empty())
            {
                return false;
            }
            JsonValue root;
            if (!ParseJsonDocument(jsonUtf8, root) || root.type != JsonType::Object)
            {
                return false;
            }
            for (const auto& [k, v] : root.objectValue)
            {
                std::string strVal;
                if (v.TryGetString(strVal))
                {
                    dest[k] = std::move(strVal);
                }
            }
            return true;
        }
    }

    std::string ReadLanguagePreference(const std::wstring& rootSettingsFolder)
    {
        const std::filesystem::path langPath = std::filesystem::path(rootSettingsFolder) / L"language.json";
        std::string utf8;
        if (!ReadFileUtf8(langPath.wstring(), utf8))
        {
            return {};
        }

        JsonValue root;
        if (!ParseJsonDocument(utf8, root) || root.type != JsonType::Object)
        {
            return {};
        }

        const JsonValue* langField = root.FindObjectField("language");
        std::string lang;
        if (langField != nullptr && langField->TryGetString(lang))
        {
            if (StartsWithInsensitive(lang, "ko"))
            {
                return std::string(kLocaleKorean);
            }
            if (StartsWithInsensitive(lang, "en"))
            {
                return std::string(kLocaleEnglish);
            }
        }
        return {};
    }

    bool WriteLanguagePreference(const std::wstring& rootSettingsFolder, std::string_view preferredLangTag)
    {
        const std::filesystem::path langPath = std::filesystem::path(rootSettingsFolder) / L"language.json";
        JsonValue root = JsonValue::MakeObject();

        // Preserve any existing unrelated fields if language.json already exists.
        std::string existing;
        if (ReadFileUtf8(langPath.wstring(), existing))
        {
            JsonValue parsed;
            if (ParseJsonDocument(existing, parsed) && parsed.type == JsonType::Object)
            {
                root = std::move(parsed);
            }
        }

        std::string normalized;
        if (StartsWithInsensitive(preferredLangTag, "ko"))
        {
            normalized = std::string(kLocaleKorean);
        }
        else if (StartsWithInsensitive(preferredLangTag, "en"))
        {
            normalized = std::string(kLocaleEnglish);
        }

        root.SetObjectField("language", JsonValue::MakeString(std::move(normalized)));
        return WriteFileUtf8Atomic(langPath.wstring(), SerializeJsonDocument(root));
    }

    std::string ResolveEffectiveLocale(std::string_view preferredLangTag, unsigned short systemUiLangId)
    {
        if (!preferredLangTag.empty())
        {
            if (StartsWithInsensitive(preferredLangTag, "ko"))
            {
                return std::string(kLocaleKorean);
            }
            return std::string(kLocaleEnglish);
        }

        if (PRIMARYLANGID(systemUiLangId) == LANG_KOREAN)
        {
            return std::string(kLocaleKorean);
        }
        return std::string(kLocaleEnglish);
    }

    std::string ResolveCurrentUserLocale(std::string_view preferredLangTag)
    {
        return ResolveEffectiveLocale(preferredLangTag, static_cast<unsigned short>(GetUserDefaultUILanguage()));
    }

    bool LocalizationTable::LoadFromJson(
        std::string_view fallbackEnJson,
        std::string_view activeLocaleJson,
        std::string activeLocaleTag)
    {
        std::unordered_map<std::string, std::string, TransparentStringHash, TransparentStringEqual> merged;
        const bool loadedFallback = MergeFlatStringObject(fallbackEnJson, merged);
        bool loadedActive = false;
        if (!activeLocaleJson.empty() && ToLowerAscii(activeLocaleTag) != ToLowerAscii(kLocaleEnglish))
        {
            loadedActive = MergeFlatStringObject(activeLocaleJson, merged);
        }

        if (!loadedFallback && !loadedActive)
        {
            return false;
        }

        m_strings = std::move(merged);
        m_activeLocale = activeLocaleTag.empty() ? std::string(kLocaleEnglish) : std::move(activeLocaleTag);
        return true;
    }

    bool LocalizationTable::LoadFromDirectory(
        const std::wstring& i18nDirectory,
        std::string_view effectiveLocaleTag,
        std::string_view embeddedFallbackEnJson)
    {
        const std::filesystem::path dir(i18nDirectory);
        std::string enJson;
        if (!ReadFileUtf8((dir / L"en-US.json").wstring(), enJson))
        {
            enJson.assign(embeddedFallbackEnJson);
        }

        std::string activeJson;
        if (!effectiveLocaleTag.empty() && ToLowerAscii(effectiveLocaleTag) != ToLowerAscii(kLocaleEnglish))
        {
            const std::filesystem::path activePath = dir / (Utf8ToWide(effectiveLocaleTag) + L".json");
            ReadFileUtf8(activePath.wstring(), activeJson);
        }

        return LoadFromJson(enJson, activeJson, std::string(effectiveLocaleTag));
    }

    const char* LocalizationTable::Get(std::string_view key, const char* fallbackDefault) const noexcept
    {
        if (const auto it = m_strings.find(key); it != m_strings.end())
        {
            return it->second.c_str();
        }
        if (fallbackDefault != nullptr)
        {
            return fallbackDefault;
        }
        return key.data() != nullptr ? key.data() : "";
    }

    std::string LocalizationTable::Format(std::string_view key, std::initializer_list<std::string_view> args) const
    {
        const char* tmpl = Get(key);
        std::string result(tmpl != nullptr ? tmpl : "");
        std::vector<std::string_view> argVec(args.begin(), args.end());

        std::string out;
        out.reserve(result.size() + 32);

        for (size_t i = 0; i < result.size();)
        {
            if (result[i] == '{' && i + 2 < result.size() && std::isdigit(static_cast<unsigned char>(result[i + 1])))
            {
                size_t endBrace = i + 1;
                size_t idx = 0;
                while (endBrace < result.size() && std::isdigit(static_cast<unsigned char>(result[endBrace])))
                {
                    idx = idx * 10 + (static_cast<size_t>(result[endBrace]) - static_cast<size_t>('0'));
                    ++endBrace;
                }
                if (endBrace < result.size() && result[endBrace] == '}' && idx < argVec.size())
                {
                    out.append(argVec[idx]);
                    i = endBrace + 1;
                    continue;
                }
            }
            out.push_back(result[i]);
            ++i;
        }

        return out;
    }

    std::string LocalizationTable::Label(std::string_view key, std::string_view imguiId) const
    {
        std::string out(Get(key));
        out.append("###");
        out.append(imguiId);
        return out;
    }
}
