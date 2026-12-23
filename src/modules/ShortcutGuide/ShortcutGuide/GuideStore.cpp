#include "GuideStore.h"

#include "../../../settings-ui/SettingsUI/JsonDoc.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <fstream>
#include <iterator>

namespace ShortcutGuide
{
    namespace
    {
        constexpr char kWindowsStem[] = "_windows";

        std::optional<std::string> ReadSmallFile(const std::filesystem::path& path)
        {
            std::error_code ec;
            const auto size = std::filesystem::file_size(path, ec);
            if (ec || size > kMaxGuideBytes)
            {
                return std::nullopt;
            }
            std::ifstream file(path, std::ios::binary);
            if (!file)
            {
                return std::nullopt;
            }
            std::string text(static_cast<size_t>(size), '\0');
            file.read(text.data(), static_cast<std::streamsize>(text.size()));
            text.resize(static_cast<size_t>(file.gcount()));
            return std::string(SettingsGui::StripUtf8Bom(text));
        }

        // Writes beside the target, then swaps, so a reader never sees half a file.
        bool WriteFileAtomically(const std::filesystem::path& path, std::string_view text)
        {
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
            std::filesystem::path temp = path;
            temp += L".tmp";
            {
                std::ofstream file(temp, std::ios::binary | std::ios::trunc);
                file.write(text.data(), static_cast<std::streamsize>(text.size()));
                file.flush();
                if (!file)
                {
                    file.close();
                    std::filesystem::remove(temp, ec);
                    return false;
                }
            }
            if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                std::filesystem::remove(temp, ec);
                return false;
            }
            return true;
        }

        std::filesystem::path JsonFile(const std::filesystem::path& dir, const std::string& stem)
        {
            return dir / (SettingsGui::Utf8ToWide(stem) + L".json");
        }
    }

    GuideStore::GuideStore(std::filesystem::path userDir, std::filesystem::path bundledDir, std::filesystem::path stateFile) :
        m_userDir(std::move(userDir)), m_bundledDir(std::move(bundledDir)), m_stateFile(std::move(stateFile))
    {
        SettingsGui::JsonValue root;
        if (const auto text = ReadSmallFile(m_stateFile); text && SettingsGui::ParseJsonDocument(*text, root))
        {
            if (const auto* contexts = root.FindObjectField("lastContext"))
            {
                for (const auto& [stem, value] : contexts->objectValue)
                {
                    if (value.type == SettingsGui::JsonType::String)
                    {
                        m_lastContexts[stem] = value.stringValue;
                    }
                }
            }
        }
    }

    std::filesystem::path GuideStore::UserFile(std::string_view exeName) const
    {
        return JsonFile(m_userDir, GuideStem(exeName));
    }

    std::optional<std::filesystem::file_time_type> GuideStore::UserFileTime(std::string_view exeName) const
    {
        std::error_code ec;
        const auto time = std::filesystem::last_write_time(UserFile(exeName), ec);
        return ec ? std::nullopt : std::optional(time);
    }

    LoadedGuide GuideStore::Load(const std::string& stem, const std::optional<std::filesystem::path>& bundledFile) const
    {
        LoadedGuide loaded;

        const std::filesystem::path userFile = JsonFile(m_userDir, stem);
        std::error_code ec;
        if (const auto time = std::filesystem::last_write_time(userFile, ec); !ec)
        {
            loaded.userFileTime = time;
            const auto text = ReadSmallFile(userFile);
            ParseResult result = text ? ParseGuide(*text) : ParseResult{ std::nullopt, "The shortcut file could not be read, or is larger than 4 MB." };
            if (!result.guide)
            {
                loaded.userFileError = std::move(result.error);
            }
            else if (result.guide->contexts.empty())
            {
                loaded.modelFailed = true;
                loaded.failedAttempts = std::move(result.guide->attempts);
            }
            else
            {
                loaded.guide = std::move(result.guide);
                loaded.origin = GuideOrigin::User;
                return loaded;
            }
        }

        if (bundledFile)
        {
            if (const auto text = ReadSmallFile(*bundledFile))
            {
                if (ParseResult result = ParseGuide(*text); result.guide && !result.guide->contexts.empty())
                {
                    loaded.guide = std::move(result.guide);
                    loaded.origin = GuideOrigin::Bundled;
                }
            }
        }
        return loaded;
    }

    LoadedGuide GuideStore::LoadForExe(std::string_view exeName) const
    {
        // index.json maps executable names to bundled files, because one guide can cover several executables.
        std::optional<std::filesystem::path> bundledFile;
        SettingsGui::JsonValue index;
        if (const auto text = ReadSmallFile(m_bundledDir / L"index.json"); text && SettingsGui::ParseJsonDocument(*text, index))
        {
            const auto* entry = index.FindObjectField(ToLowerAscii(exeName));
            if (entry != nullptr && entry->type == SettingsGui::JsonType::String)
            {
                bundledFile = m_bundledDir / SettingsGui::Utf8ToWide(entry->stringValue);
            }
        }
        return Load(GuideStem(exeName), bundledFile);
    }

    LoadedGuide GuideStore::LoadWindows() const
    {
        return Load(kWindowsStem, JsonFile(m_bundledDir, kWindowsStem));
    }

    std::string GuideStore::ImportForExe(std::string_view exeName, std::string_view clipboardText) const
    {
        const std::string_view json = ExtractJsonObject(clipboardText);
        if (json.empty())
        {
            return "The clipboard has no shortcut data. Copy the model's whole reply, then import again.";
        }
        const ParseResult result = ParseGuide(json);
        if (!result.guide)
        {
            return result.error;
        }
        if (!GuideMatchesExe(*result.guide, exeName))
        {
            return "This data is for " + result.guide->exeNames.front() + ", not " + std::string(exeName) + ".";
        }
        if (!WriteFileAtomically(UserFile(exeName), json))
        {
            return "The shortcut file could not be saved.";
        }
        return {};
    }

    std::string GuideStore::LastContext(const std::string& guideStem) const
    {
        const auto it = m_lastContexts.find(guideStem);
        return it != m_lastContexts.end() ? it->second : std::string{};
    }

    void GuideStore::SetLastContext(const std::string& guideStem, const std::string& contextName)
    {
        std::string& stored = m_lastContexts[guideStem];
        if (stored != contextName)
        {
            stored = contextName;
            m_stateChanged = true;
        }
    }

    void GuideStore::SaveState() const
    {
        if (!m_stateChanged)
        {
            return;
        }
        auto contexts = SettingsGui::JsonValue::MakeObject();
        for (const auto& [stem, name] : m_lastContexts)
        {
            contexts.SetObjectField(stem, SettingsGui::JsonValue::MakeString(name));
        }
        auto root = SettingsGui::JsonValue::MakeObject();
        root.SetObjectField("lastContext", std::move(contexts));
        WriteFileAtomically(m_stateFile, SettingsGui::SerializeJsonDocument(root));
    }
}
