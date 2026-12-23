#include "pch.h"

#include "JsonDoc.h"
#include "PanelLayout.h"
#include "SettingsModel.h"
#include "Theme.h"

#include <algorithm>
#include <cmath>
#include <set>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace SettingsGui;

// Checks for the rules in docs/specs/visual-identity.md that a test can check.
namespace SettingsUIUnitTests
{
    TEST_CLASS(VisualIdentityTests)
    {
        static float Luminance(const ImVec4& color)
        {
            const auto linear = [](float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); };
            return 0.2126f * linear(color.x) + 0.7152f * linear(color.y) + 0.0722f * linear(color.z);
        }

        static float Contrast(const ImVec4& a, const ImVec4& b)
        {
            const float first = Luminance(a);
            const float second = Luminance(b);
            return (std::max(first, second) + 0.05f) / (std::min(first, second) + 0.05f);
        }

        // Two or more Latin letters in a row and none of them small.
        static constexpr bool IsShouted(std::string_view word)
        {
            return std::count_if(word.begin(), word.end(), [](char c) { return c >= 'A' && c <= 'Z'; }) >= 2 &&
                   std::none_of(word.begin(), word.end(), [](char c) { return c >= 'a' && c <= 'z'; });
        }

        static void CheckContrast(const Theme::OverseerPalette& p)
        {
            for (const ImVec4& background : { p.bgVoid, p.bgPanel, p.bgRaised })
            {
                for (const ImVec4& text : { p.fgHot, p.fgPrimary, p.fgMid, p.stateWarn, p.stateError })
                {
                    Assert::IsTrue(Contrast(text, background) >= 4.5f);
                }
            }
            // Rows of a module that is off are faded but can still be used.
            const auto faded = [&p](const ImVec4& c) {
                const float a = p.offAlpha;
                return ImVec4(p.bgVoid.x + (c.x - p.bgVoid.x) * a, p.bgVoid.y + (c.y - p.bgVoid.y) * a, p.bgVoid.z + (c.z - p.bgVoid.z) * a, 1.0f);
            };
            Assert::IsTrue(Contrast(faded(p.fgMid), p.bgVoid) >= 4.5f);
            Assert::IsTrue(Contrast(faded(p.fgHot), p.bgVoid) >= 4.5f);
            for (const ImVec4& fill : { p.accentFill, p.accentHover })
            {
                Assert::IsTrue(Contrast(p.onAccent, fill) >= 4.5f);
            }
            Assert::IsTrue(Contrast(p.bgVoid, p.stateError) >= 4.5f);
            // A yellow fill is hard to see on a light window, so its edge must show where it ends.
            for (const ImVec4& background : { p.bgVoid, p.bgPanel, p.bgRaised })
            {
                Assert::IsTrue(Contrast(p.accentEdge, background) >= 3.0f);
            }
        }

    public:
        TEST_METHOD(TextIsReadableOnEveryBackground)
        {
            CheckContrast(Theme::MakePalette(Overseer::kDark));
            CheckContrast(Theme::MakePalette(Overseer::kLight));
        }

        TEST_METHOD(ColorSchemeFollowsWindowsByDefault)
        {
            using Overseer::Preference;
            Assert::IsTrue(&Overseer::Choose(Preference::System, true) == &Overseer::kLight);
            Assert::IsTrue(&Overseer::Choose(Preference::System, false) == &Overseer::kDark);
            Assert::IsTrue(&Overseer::Choose(Preference::Light, false) == &Overseer::kLight);
            Assert::IsTrue(&Overseer::Choose(Preference::Dark, true) == &Overseer::kDark);
        }

        TEST_METHOD(ColorSchemeIsReadFromTheGeneralSettings)
        {
            using Overseer::ParsePreference;
            using Overseer::Preference;
            Assert::IsTrue(ParsePreference("") == Preference::System);
            Assert::IsTrue(ParsePreference("{}") == Preference::System);
            Assert::IsTrue(ParsePreference(R"({"theme":"system"})") == Preference::System);
            Assert::IsTrue(ParsePreference(R"({"theme":"purple"})") == Preference::System);
            Assert::IsTrue(ParsePreference(R"({"theme":true,"x":"light"})") == Preference::System);
            Assert::IsTrue(ParsePreference(R"({"enabled":{"Peek":true},"theme" : "light"})") == Preference::Light);
            Assert::IsTrue(ParsePreference(R"({"a":"theme","b":"light"})") == Preference::System);
            Assert::IsTrue(ParsePreference(R"({"nested":{"theme":"light"},"theme":"dark"})") == Preference::Dark);
            Assert::IsTrue(ParsePreference(R"({"path":"C:\\\"}{","theme":"dark"})") == Preference::Dark);
            Assert::IsTrue(ParsePreference(R"({"theme":"lig)") == Preference::System);
        }

        TEST_METHOD(SavingTheColorSchemeKeepsOtherSettings)
        {
            const std::string json = SetColorSchemeInJson(R"({"enabled":{"Peek":false},"theme":"system","other":42})", Overseer::Preference::Light);
            Assert::IsTrue(Overseer::ParsePreference(json) == Overseer::Preference::Light);
            JsonValue root;
            Assert::IsTrue(ParseJsonDocument(json, root));
            bool enabled = true;
            Assert::IsTrue(root.FindAtPath({ "enabled", "Peek" })->TryGetBool(enabled) && !enabled);
            int64_t other = 0;
            Assert::IsTrue(root.FindObjectField("other")->TryGetInt64(other) && other == 42);
            Assert::IsTrue(Overseer::ParsePreference(SetColorSchemeInJson("", Overseer::Preference::Dark)) == Overseer::Preference::Dark);
        }

        TEST_METHOD(ThemeSetsEveryImGuiColor)
        {
            ImGuiContext* context = ImGui::CreateContext();
            Theme::ApplyOverseerStyle(1.0f);
            ImGuiStyle stock;
            Theme::GetOverseerPalette().light ? ImGui::StyleColorsLight(&stock) : ImGui::StyleColorsDark(&stock);
            const ImGuiStyle& style = ImGui::GetStyle();
            for (int i = 0; i < ImGuiCol_COUNT; ++i)
            {
                const ImVec4& ours = style.Colors[i];
                const ImVec4& theirs = stock.Colors[i];
                const bool same = ours.x == theirs.x && ours.y == theirs.y && ours.z == theirs.z && ours.w == theirs.w;
                const std::wstring message = L"Stock ImGui colour left in the theme: " + std::to_wstring(i);
                Assert::IsTrue(!same || ours.w == 0.0f, message.c_str());
            }
            ImGui::DestroyContext(context);
        }

        TEST_METHOD(StringsUseSentenceCaseWithoutBrackets)
        {
            const std::set<std::string> flavour{ "about.brand", "splash.title" };
            const std::set<std::string> names{ "ARM", "DNF", "GPO", "ID", "JSON", "KR", "LL", "MIT", "OCR", "OK", "PC", "SHA", "SIL", "UI", "URL", "US", "VT" };
            const std::filesystem::path folder =
                std::filesystem::path(__FILE__).parent_path().parent_path() / L"SettingsUI" / L"Resources" / L"i18n";
            for (const wchar_t* file : { L"en-US.json", L"ko-KR.json" })
            {
                std::string utf8;
                JsonValue root;
                Assert::IsTrue(ReadFileUtf8((folder / file).wstring(), utf8));
                Assert::IsTrue(ParseJsonDocument(utf8, root));
                for (const auto& [key, value] : root.objectValue)
                {
                    std::string text;
                    Assert::IsTrue(value.TryGetString(text));
                    const std::wstring message = std::wstring(file) + L": " + std::wstring(key.begin(), key.end());
                    Assert::IsTrue(text.find('[') == std::string::npos, message.c_str());
                    std::string word;
                    for (const char c : text + " ")
                    {
                        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))
                        {
                            word.push_back(c);
                            continue;
                        }
                        Assert::IsTrue(!IsShouted(word) || names.contains(word) || flavour.contains(key), message.c_str());
                        word.clear();
                    }
                }
            }
        }
    };
}
