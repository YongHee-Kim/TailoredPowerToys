#pragma once

#include "GuideModel.h"

#include <filesystem>
#include <map>
#include <optional>
#include <string>

namespace ShortcutGuide
{
    enum class GuideOrigin
    {
        None,
        User,
        Bundled
    };

    struct LoadedGuide
    {
        std::optional<Guide> guide; // Has shortcuts when set.
        GuideOrigin origin = GuideOrigin::None;
        std::vector<Attempt> failedAttempts; // From a user file with status "not_found".
        bool modelFailed = false;
        std::string userFileError; // The user file exists but could not be used.
        std::optional<std::filesystem::file_time_type> userFileTime;
    };

    // Finds, loads and saves guide files. A file in userDir wins over a bundled one.
    class GuideStore
    {
    public:
        GuideStore(std::filesystem::path userDir, std::filesystem::path bundledDir, std::filesystem::path stateFile);

        LoadedGuide LoadForExe(std::string_view exeName) const;
        LoadedGuide LoadWindows() const;

        std::filesystem::path UserFile(std::string_view exeName) const;
        std::optional<std::filesystem::file_time_type> UserFileTime(std::string_view exeName) const;

        // Checks a chat reply and saves the JSON in it. Returns an error for the user, or an empty string.
        std::string ImportForExe(std::string_view exeName, std::string_view clipboardText) const;

        std::string LastContext(const std::string& guideStem) const;
        void SetLastContext(const std::string& guideStem, const std::string& contextName);
        void SaveState() const;

    private:
        LoadedGuide Load(const std::string& stem, const std::optional<std::filesystem::path>& bundledFile) const;

        std::filesystem::path m_userDir;
        std::filesystem::path m_bundledDir;
        std::filesystem::path m_stateFile;
        std::map<std::string, std::string> m_lastContexts;
        bool m_stateChanged = false;
    };
}
