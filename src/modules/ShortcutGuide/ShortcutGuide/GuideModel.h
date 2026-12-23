#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Pure guide data: parsing, searching and prompt text. No window, file or registry access, so it is unit tested directly.
namespace ShortcutGuide
{
    // Keys held together. Modifiers come first, in the order Ctrl, Alt, Shift, Win. Labels are ready to display.
    struct Chord
    {
        std::vector<std::string> keys;
    };

    // Chords pressed one after another. Most bindings have a single chord.
    struct Binding
    {
        std::vector<Chord> chords;
    };

    struct Shortcut
    {
        std::string name;
        std::vector<Binding> bindings; // Alternatives: any one of them triggers the action.
        bool essential = false;
        bool unverified = false;
    };

    struct Section
    {
        std::string name;
        std::vector<Shortcut> shortcuts;
    };

    // A panel, editor or mode of the app. Shown as one tab.
    struct Context
    {
        std::string name;
        std::string when;
        std::vector<Section> sections;

        size_t ShortcutCount() const noexcept;
    };

    struct Attempt
    {
        std::string looked;
        std::string result;
    };

    enum class GuideStatus
    {
        Found,
        Partial,
        NotFound
    };

    struct Guide
    {
        std::string appName;
        std::string appVersion;
        std::vector<std::string> exeNames;
        GuideStatus status = GuideStatus::Found;
        std::vector<Context> contexts;
        std::vector<std::string> sources;
        std::vector<Attempt> attempts;

        size_t ShortcutCount() const noexcept;
    };

    struct ParseResult
    {
        std::optional<Guide> guide;
        std::string error; // Set when guide is empty. Written for the user.
    };

    struct PromptInput
    {
        std::string appName;
        std::string exeName;
        std::string exePath;
        std::string appVersion;
        std::string outputPath;
        std::vector<Attempt> previousAttempts;
    };

    inline constexpr size_t kMaxGuideBytes = 4 * 1024 * 1024;

    bool ParseBinding(std::string_view text, Binding& outBinding);
    ParseResult ParseGuide(std::string_view utf8Json);

    // Returns the JSON object inside a chat reply, dropping code fences and surrounding prose.
    std::string_view ExtractJsonObject(std::string_view text) noexcept;

    // True when the guide names no executables, or names this one. Compares without case or ".exe".
    bool GuideMatchesExe(const Guide& guide, std::string_view exeName);

    // Ignores trailing zeros: Windows reports "1.4.0.0" for an app that calls itself "1.4".
    constexpr bool IsSameVersion(std::string_view a, std::string_view b) noexcept
    {
        const auto trim = [](std::string_view version) {
            while (version.ends_with(".0"))
            {
                version.remove_suffix(2);
            }
            return version;
        };
        return trim(a) == trim(b);
    }

    // "UnrealEditor.exe" -> "unrealeditor". Used as the guide file name.
    std::string GuideStem(std::string_view exeName);

    std::string ToLowerAscii(std::string_view text);

    class SearchQuery
    {
    public:
        explicit SearchQuery(std::string_view text);

        bool Empty() const noexcept { return m_terms.empty(); }
        bool Matches(const Shortcut& shortcut) const;

        // Position of the whole query inside a name, for highlighting. npos when it is not there.
        size_t FindInName(std::string_view name) const;
        size_t Length() const noexcept { return m_text.size(); }

    private:
        bool MatchesBinding(const Binding& binding) const;

        std::string m_text;
        std::vector<std::string> m_terms;
    };

    std::string BuildPrompt(const PromptInput& input);
}
