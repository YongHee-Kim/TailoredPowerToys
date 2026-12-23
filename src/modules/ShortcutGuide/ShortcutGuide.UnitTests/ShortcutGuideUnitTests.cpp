#include "../ShortcutGuide/GuideModel.h"
#include "../ShortcutGuide/GuideStore.h"

#include "../../../settings-ui/SettingsUI/JsonDoc.h"

#include <Windows.h>

#include <CppUnitTest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace ShortcutGuide;

namespace
{
    std::string Keys(std::string_view text)
    {
        Binding binding;
        if (!ParseBinding(text, binding))
        {
            return "<invalid>";
        }
        std::string joined;
        for (const auto& chord : binding.chords)
        {
            joined += joined.empty() ? "" : " > ";
            for (size_t i = 0; i < chord.keys.size(); ++i)
            {
                joined += (i > 0 ? "|" : "") + chord.keys[i];
            }
        }
        return joined;
    }

    std::string GuideJson(std::string_view exe, std::string_view name, std::string_view keys = "\"Ctrl+S\"")
    {
        return "{\"schemaVersion\":1,\"app\":{\"name\":\"App\",\"exe\":[\"" + std::string(exe) + "\"],\"version\":\"1.2\"},\"status\":\"found\","
               "\"contexts\":[{\"name\":\"Global\",\"sections\":[{\"name\":\"File\",\"shortcuts\":[{\"name\":\"" + std::string(name) + "\",\"keys\":[" + std::string(keys) + "]}]}]}]}";
    }

    constexpr char kNotFound[] =
        "{\"schemaVersion\":1,\"app\":{\"name\":\"App\",\"exe\":[\"app.exe\"]},\"status\":\"not_found\",\"contexts\":[],"
        "\"attempts\":[{\"looked\":\"Install folder\",\"result\":\"Only compiled files\"}]}";

    Shortcut MakeShortcut(std::string name, std::string_view keys)
    {
        Shortcut shortcut;
        shortcut.name = std::move(name);
        Binding binding;
        Assert::IsTrue(ParseBinding(keys, binding));
        shortcut.bindings.push_back(std::move(binding));
        return shortcut;
    }

    void WriteText(const std::filesystem::path& path, std::string_view text)
    {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << text;
    }

    std::filesystem::path BundledGuidesDir()
    {
        return std::filesystem::path(__FILE__).parent_path().parent_path() / L"ShortcutGuide" / L"Assets" / L"ShortcutGuide" / L"Guides";
    }

    struct TempStore
    {
        std::filesystem::path root;

        TempStore()
        {
            root = std::filesystem::temp_directory_path() / (L"ShortcutGuideTests-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
            std::filesystem::create_directories(root);
        }
        ~TempStore()
        {
            std::error_code ec;
            std::filesystem::remove_all(root, ec);
        }
        GuideStore Open() const { return GuideStore(root / L"apps", root / L"bundled", root / L"state.json"); }
    };
}

namespace ShortcutGuideUnitTests
{
    TEST_CLASS(BindingTests)
    {
    public:
        TEST_METHOD(ParsesChordsSequencesAndAliases)
        {
            Assert::AreEqual(std::string("Ctrl|Shift|R"), Keys("Ctrl+Shift+R"));
            Assert::AreEqual(std::string("Ctrl|Alt|Shift|Win|S"), Keys("win+shift+alt+control+s"));
            Assert::AreEqual(std::string("Ctrl|K > Ctrl|S"), Keys("Ctrl+K Ctrl+S"));
            Assert::AreEqual(std::string("F5"), Keys("F5"));
            Assert::AreEqual(std::string("Alt|PgUp"), Keys("Alt+PageUp"));
            Assert::AreEqual(std::string("Ctrl|Num +"), Keys("Ctrl+NumPlus"));
            Assert::AreEqual(std::string("Alt|Underlined letter"), Keys("Alt+Underlined_letter"));
        }

        TEST_METHOD(PlusKeyWorksInEverySpelling)
        {
            Assert::AreEqual(std::string("Ctrl|+"), Keys("Ctrl+Plus"));
            Assert::AreEqual(std::string("Ctrl|+"), Keys("Ctrl++"));
            Assert::AreEqual(std::string("+"), Keys("+"));
        }

        TEST_METHOD(AcceptsSpacesThatModelsAdd)
        {
            Assert::AreEqual(std::string("Ctrl|S"), Keys("Ctrl + S"));
            Assert::AreEqual(std::string("Ctrl|Shift|S"), Keys(" Ctrl  +  Shift + S "));
            Assert::AreEqual(std::string("Ctrl|K > Ctrl|S"), Keys("Ctrl + K  Ctrl + S"));
            Assert::AreEqual(std::string("Ctrl|+"), Keys("Ctrl + +"));
            Assert::AreEqual(std::string("Ctrl|PgUp"), Keys("Ctrl + Page Up"));
            Assert::AreEqual(std::string("Ctrl|Num +"), Keys("Ctrl+Num Plus"));
            Assert::AreEqual(std::string("Ctrl|Num +"), Keys("Ctrl+Num +"));
            Assert::AreEqual(std::string("Ctrl|Num -"), Keys("Ctrl+Numpad -"));
            Assert::AreEqual(std::string("Num 5"), Keys("Numpad5"));
            Assert::AreEqual(std::string("Alt|Left"), Keys("Alt+Left Arrow"));
            Assert::AreEqual(std::string("G > Left"), Keys("G Left"));
            Assert::AreEqual(std::string("Page > X"), Keys("Page X"));
        }

        TEST_METHOD(RejectsEmptyAndOversizedBindings)
        {
            Assert::AreEqual(std::string("<invalid>"), Keys(""));
            Assert::AreEqual(std::string("<invalid>"), Keys("   "));
            Assert::AreEqual(std::string("<invalid>"), Keys("A+B+C+D+E+F+G+H+I"));
            Assert::AreEqual(std::string("<invalid>"), Keys("A B C D E F G"));
        }
    };

    TEST_CLASS(ParseTests)
    {
    public:
        TEST_METHOD(ReadsEveryField)
        {
            const ParseResult result = ParseGuide(
                R"({"schemaVersion":1,"app":{"name":"Orca","exe":["Orca.exe"],"version":"2.0"},"status":"partial","sources":["a.js"],
                "contexts":[{"name":"Editor","when":"When a file has focus","sections":[{"name":"Edit","shortcuts":[
                {"name":"Redo","keys":["Ctrl+Y","Ctrl+Shift+Z"],"essential":true},{"name":"Undo","keys":"Ctrl+Z","unverified":true}]}]}]})");
            Assert::IsTrue(result.guide.has_value());
            Assert::AreEqual(std::string("Orca"), result.guide->appName);
            Assert::AreEqual(std::string("2.0"), result.guide->appVersion);
            Assert::IsTrue(result.guide->status == GuideStatus::Partial);
            Assert::AreEqual(size_t{ 1 }, result.guide->sources.size());
            Assert::AreEqual(std::string("When a file has focus"), result.guide->contexts[0].when);
            const auto& shortcuts = result.guide->contexts[0].sections[0].shortcuts;
            Assert::AreEqual(size_t{ 2 }, shortcuts[0].bindings.size());
            Assert::IsTrue(shortcuts[0].essential);
            Assert::AreEqual(size_t{ 1 }, shortcuts[1].bindings.size()); // A plain string is accepted.
            Assert::IsTrue(shortcuts[1].unverified);
        }

        TEST_METHOD(KeepsAttemptsWhenNothingWasFound)
        {
            const ParseResult result = ParseGuide(kNotFound);
            Assert::IsTrue(result.guide.has_value());
            Assert::IsTrue(result.guide->status == GuideStatus::NotFound);
            Assert::AreEqual(std::string("Only compiled files"), result.guide->attempts[0].result);
        }

        TEST_METHOD(RejectsBadInputWithoutCrashing)
        {
            for (const std::string_view text : { "", "{", "[]", "null", "{}", "{\"schemaVersion\":2}", "{\"schemaVersion\":\"1\"}",
                                                 "{\"schemaVersion\":1}", "{\"schemaVersion\":1,\"contexts\":5}",
                                                 "{\"schemaVersion\":1,\"contexts\":[1,null,{\"sections\":[2,{\"shortcuts\":[3,{},{\"name\":\"x\"},{\"keys\":[\"A\"]}]}]}]}" })
            {
                const ParseResult result = ParseGuide(text);
                Assert::IsFalse(result.guide.has_value());
                Assert::IsFalse(result.error.empty());
            }
            const std::string valid = GuideJson("app.exe", "Save");
            for (size_t length = 0; length < valid.size(); ++length)
            {
                Assert::IsFalse(ParseGuide(std::string_view(valid).substr(0, length)).guide.has_value());
            }
            Assert::IsFalse(ParseGuide(std::string(kMaxGuideBytes + 1, ' ')).guide.has_value());
        }

        TEST_METHOD(CleansTextFromModels)
        {
            const ParseResult result = ParseGuide(GuideJson("app.exe", "Save\\n\\t  all" + std::string(1000, 'x')));
            const std::string& name = result.guide->contexts[0].sections[0].shortcuts[0].name;
            Assert::IsTrue(name.starts_with("Save all"));
            Assert::IsTrue(name.size() <= 300);
        }

        TEST_METHOD(FindsJsonInsideAChatReply)
        {
            Assert::AreEqual(std::string("{\"a\":{}}"), std::string(ExtractJsonObject("Here it is:\n```json\n{\"a\":{}}\n```\nDone.")));
            Assert::IsTrue(ExtractJsonObject("no data").empty());
            Assert::IsTrue(ExtractJsonObject("} {").empty());
        }

        TEST_METHOD(VersionComparisonIgnoresTrailingZeros)
        {
            Assert::IsTrue(IsSameVersion("1.4.295", "1.4.295.0"));
            Assert::IsTrue(IsSameVersion("5.9.0.0", "5.9"));
            Assert::IsFalse(IsSameVersion("5.9", "5.10"));
            Assert::IsFalse(IsSameVersion("1.0.1", "1.1"));
        }

        TEST_METHOD(EveryBundledGuideIsValid)
        {
            const auto dir = BundledGuidesDir();
            std::ifstream indexFile(dir / L"index.json", std::ios::binary);
            const std::string indexText{ std::istreambuf_iterator<char>(indexFile), {} };
            SettingsGui::JsonValue index;
            Assert::IsTrue(SettingsGui::ParseJsonDocument(indexText, index));
            Assert::IsTrue(index.objectValue.size() >= 42);

            const GuideStore store(dir / L"none", dir, dir / L"none.json");
            for (const auto& [exe, file] : index.objectValue)
            {
                const LoadedGuide loaded = store.LoadForExe(exe);
                const std::wstring message = SettingsGui::Utf8ToWide(exe);
                Assert::IsTrue(loaded.guide.has_value(), message.c_str());
                Assert::IsTrue(loaded.origin == GuideOrigin::Bundled, message.c_str());
                Assert::IsTrue(GuideMatchesExe(*loaded.guide, exe), message.c_str());
                Assert::IsTrue(loaded.guide->ShortcutCount() >= 10, message.c_str());
            }
            Assert::IsTrue(store.LoadWindows().guide->contexts.size() >= 5);
        }
    };

    TEST_CLASS(SearchTests)
    {
    public:
        TEST_METHOD(MatchesNamesAndKeys)
        {
            const Shortcut save = MakeShortcut("Save all files", "Ctrl+Shift+S");
            Assert::IsTrue(SearchQuery("").Matches(save));
            Assert::IsTrue(SearchQuery("SAVE").Matches(save));
            Assert::IsTrue(SearchQuery("ctrl shift s").Matches(save));
            Assert::IsTrue(SearchQuery("shift+ctrl").Matches(save));
            Assert::IsTrue(SearchQuery("control").Matches(save));
            Assert::IsTrue(SearchQuery("files save").Matches(save));
            Assert::IsFalse(SearchQuery("ctrl shift x").Matches(save));
            Assert::IsFalse(SearchQuery("open").Matches(save));
        }

        TEST_METHOD(OneLetterSearchesKeysOnly)
        {
            Assert::IsTrue(SearchQuery("s").Matches(MakeShortcut("Write file", "Ctrl+S")));
            Assert::IsFalse(SearchQuery("s").Matches(MakeShortcut("Save file", "Ctrl+W")));
            Assert::IsTrue(SearchQuery("+").Matches(MakeShortcut("Zoom in", "Ctrl+Plus")));
        }
    };

    TEST_CLASS(StoreTests)
    {
    public:
        TEST_METHOD(UserGuideWinsAndFallsBackToBundled)
        {
            const TempStore temp;
            WriteText(temp.root / L"bundled" / L"index.json", "{\"app.exe\":\"shared.json\"}");
            WriteText(temp.root / L"bundled" / L"shared.json", GuideJson("app.exe", "Bundled"));
            const GuideStore store = temp.Open();
            Assert::IsTrue(store.LoadForExe("App.exe").origin == GuideOrigin::Bundled);
            Assert::IsTrue(store.LoadForExe("Other.exe").origin == GuideOrigin::None);

            WriteText(temp.root / L"apps" / L"app.json", GuideJson("app.exe", "Mine"));
            const LoadedGuide mine = store.LoadForExe("App.exe");
            Assert::IsTrue(mine.origin == GuideOrigin::User);
            Assert::AreEqual(std::string("Mine"), mine.guide->contexts[0].sections[0].shortcuts[0].name);

            // A failed or broken user file must not hide the bundled guide.
            WriteText(temp.root / L"apps" / L"app.json", kNotFound);
            const LoadedGuide failed = store.LoadForExe("App.exe");
            Assert::IsTrue(failed.origin == GuideOrigin::Bundled);
            Assert::IsTrue(failed.modelFailed);
            Assert::AreEqual(size_t{ 1 }, failed.failedAttempts.size());

            WriteText(temp.root / L"apps" / L"app.json", "{ broken");
            const LoadedGuide broken = store.LoadForExe("App.exe");
            Assert::IsTrue(broken.origin == GuideOrigin::Bundled);
            Assert::IsFalse(broken.userFileError.empty());
        }

        TEST_METHOD(ImportChecksTheAppBeforeSaving)
        {
            const TempStore temp;
            const GuideStore store = temp.Open();
            Assert::IsFalse(store.ImportForExe("app.exe", "hello").empty());
            Assert::IsFalse(store.ImportForExe("app.exe", GuideJson("other.exe", "Save")).empty());
            Assert::IsFalse(store.UserFileTime("app.exe").has_value());

            Assert::AreEqual(std::string(), store.ImportForExe("App.exe", "```json\n" + GuideJson("app", "Save") + "\n```"));
            Assert::IsTrue(store.LoadForExe("App.exe").origin == GuideOrigin::User);
        }

        TEST_METHOD(RemembersTheLastContext)
        {
            const TempStore temp;
            GuideStore store = temp.Open();
            store.SetLastContext("unrealeditor", "Sequencer");
            store.SaveState();
            Assert::AreEqual(std::string("Sequencer"), temp.Open().LastContext("unrealeditor"));
            Assert::AreEqual(std::string(), temp.Open().LastContext("orca"));
        }
    };

    TEST_CLASS(PromptTests)
    {
    public:
        TEST_METHOD(ContainsTheTargetAndEarlierAttempts)
        {
            PromptInput input{ "My \"App\"", "app.exe", "%ProgramFiles%\\App\\app.exe", "1.2", "%LOCALAPPDATA%\\apps\\app.json", {} };
            const std::string first = BuildPrompt(input);
            Assert::IsTrue(first.find(input.exePath) != std::string::npos);
            Assert::IsTrue(first.find(input.outputPath) != std::string::npos);
            Assert::IsTrue(first.find("\"name\": \"My \\\"App\\\"\"") != std::string::npos);
            Assert::IsTrue(first.find("earlier model") == std::string::npos);

            input.previousAttempts.push_back({ "Install folder", "Only compiled files" });
            Assert::IsTrue(BuildPrompt(input).find("- Looked: Install folder | Result: Only compiled files") != std::string::npos);
        }

        TEST_METHOD(ExampleInThePromptIsAValidGuide)
        {
            std::string prompt = BuildPrompt({ "App", "app.exe", "C:\\app.exe", "", "C:\\app.json", {} });
            const size_t start = prompt.find("{\n  \"schemaVersion\"");
            const size_t end = prompt.find("\n}\n", start);
            const ParseResult result = ParseGuide(std::string_view(prompt).substr(start, end + 2 - start));
            Assert::IsTrue(result.guide.has_value(), SettingsGui::Utf8ToWide(result.error).c_str());
            Assert::IsTrue(GuideMatchesExe(*result.guide, "App.exe"));
        }
    };
}
