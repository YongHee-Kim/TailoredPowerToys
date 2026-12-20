// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "CppUnitTest.h"

#include "DisplayModels.h"
#include "DisplayToggleSettings.h"

#include <Windows.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace DisplayToggleCore;

namespace
{
    std::filesystem::path MakeTempDir(const wchar_t* tag)
    {
        const auto dir = std::filesystem::temp_directory_path() /
            (std::wstring(L"DisplayToggleUnitTests_") + tag + L"_" + std::to_wstring(GetCurrentProcessId()));
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        return dir;
    }

    struct ScopedTempDir
    {
        std::filesystem::path path;
        explicit ScopedTempDir(const wchar_t* tag)
            : path(MakeTempDir(tag))
        {
        }
        ~ScopedTempDir() noexcept
        {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
        ScopedTempDir(const ScopedTempDir&) = delete;
        ScopedTempDir& operator=(const ScopedTempDir&) = delete;
    };

    std::string ReadAllBytes(const std::filesystem::path& filePath)
    {
        std::ifstream ifs(filePath, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }

    void WriteAllBytes(const std::filesystem::path& filePath, std::string_view content)
    {
        std::ofstream ofs(filePath, std::ios::binary | std::ios::trunc);
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    }

    DisplaySnapshot MakePcSnapshot()
    {
        return DisplaySnapshot{
            .displays = {
                ActiveDisplay{ .name = L"Built-in Display", .internal = true, .sourceLow = 1, .sourceHigh = 0, .sourceId = 0 }
            }
        };
    }

    DisplaySnapshot MakeSecondSnapshot()
    {
        return DisplaySnapshot{
            .displays = {
                ActiveDisplay{ .name = L"DELL U2723QE", .internal = false, .sourceLow = 1, .sourceHigh = 0, .sourceId = 1 }
            }
        };
    }

    DisplaySnapshot MakeExtendSnapshot()
    {
        return DisplaySnapshot{
            .displays = {
                ActiveDisplay{ .name = L"Built-in Display", .internal = true, .sourceLow = 1, .sourceHigh = 0, .sourceId = 0 },
                ActiveDisplay{ .name = L"DELL U2723QE", .internal = false, .sourceLow = 1, .sourceHigh = 0, .sourceId = 1 }
            }
        };
    }

    DisplaySnapshot MakeDuplicateSnapshot()
    {
        return DisplaySnapshot{
            .displays = {
                ActiveDisplay{ .name = L"Built-in Display", .internal = true, .sourceLow = 1, .sourceHigh = 0, .sourceId = 0 },
                ActiveDisplay{ .name = L"DELL U2723QE", .internal = false, .sourceLow = 1, .sourceHigh = 0, .sourceId = 0 }
            }
        };
    }
}

namespace DisplayToggleUnitTests
{
    TEST_CLASS(DisplayToggleCoreTests)
    {
    public:
        TEST_METHOD(TogglePairAndPreviewParsing)
        {
            Assert::IsTrue(ParseTogglePair(L"1") == TogglePair::Second);
            Assert::IsTrue(ParseTogglePair(L"second") == TogglePair::Second);
            Assert::IsTrue(ParseTogglePair(L"EXTERNAL") == TogglePair::Second);
            Assert::IsTrue(ParseTogglePair(L"  Second \t") == TogglePair::Second);

            Assert::IsTrue(ParseTogglePair(L"2") == TogglePair::Extend);
            Assert::IsTrue(ParseTogglePair(L"Extend") == TogglePair::Extend);

            Assert::IsTrue(ParseTogglePair(L"3") == TogglePair::Duplicate);
            Assert::IsTrue(ParseTogglePair(L"dUpLiCaTe") == TogglePair::Duplicate);
            Assert::IsTrue(ParseTogglePair(L"CLONE") == TogglePair::Duplicate);

            Assert::IsFalse(ParseTogglePair(L"").has_value());
            Assert::IsFalse(ParseTogglePair(L"0").has_value());
            Assert::IsFalse(ParseTogglePair(L"4").has_value());
            Assert::IsFalse(ParseTogglePair(L"pc").has_value());
            Assert::IsFalse(ParseTogglePair(L"invalid").has_value());

            Assert::IsTrue(ParsePreviewMode(L"pc") == DisplayMode::PcScreen);
            Assert::IsTrue(ParsePreviewMode(L"INTERNAL") == DisplayMode::PcScreen);
            Assert::IsTrue(ParsePreviewMode(L"second") == DisplayMode::SecondScreen);
            Assert::IsTrue(ParsePreviewMode(L"External") == DisplayMode::SecondScreen);
            Assert::IsTrue(ParsePreviewMode(L"EXTEND") == DisplayMode::Extend);
            Assert::IsTrue(ParsePreviewMode(L"duplicate") == DisplayMode::Duplicate);
            Assert::IsTrue(ParsePreviewMode(L"Clone") == DisplayMode::Duplicate);

            Assert::IsFalse(ParsePreviewMode(L"").has_value());
            Assert::IsFalse(ParsePreviewMode(L"1").has_value());
            Assert::IsFalse(ParsePreviewMode(L"unknown").has_value());

            Assert::IsTrue(PartnerMode(TogglePair::Second) == DisplayMode::SecondScreen);
            Assert::IsTrue(PartnerMode(TogglePair::Extend) == DisplayMode::Extend);
            Assert::IsTrue(PartnerMode(TogglePair::Duplicate) == DisplayMode::Duplicate);

            Assert::IsTrue(ChooseTargetFromCurrent(TogglePair::Second, DisplayMode::PcScreen) == DisplayMode::SecondScreen);
            Assert::IsTrue(ChooseTargetFromCurrent(TogglePair::Extend, DisplayMode::PcScreen) == DisplayMode::Extend);
            Assert::IsTrue(ChooseTargetFromCurrent(TogglePair::Duplicate, DisplayMode::PcScreen) == DisplayMode::Duplicate);
            Assert::IsTrue(ChooseTargetFromCurrent(TogglePair::Second, DisplayMode::SecondScreen) == DisplayMode::PcScreen);
            Assert::IsTrue(ChooseTargetFromCurrent(TogglePair::Second, DisplayMode::Extend) == DisplayMode::PcScreen);
            Assert::IsTrue(ChooseTargetFromCurrent(TogglePair::Extend, DisplayMode::Duplicate) == DisplayMode::PcScreen);

            Assert::AreEqual(L"PC Screen", std::wstring(ModeTitle(DisplayMode::PcScreen)).c_str());
            Assert::AreEqual(L"Second Screen", std::wstring(ModeTitle(DisplayMode::SecondScreen)).c_str());
            Assert::AreEqual(L"Extend", std::wstring(ModeTitle(DisplayMode::Extend)).c_str());
            Assert::AreEqual(L"Duplicate", std::wstring(ModeTitle(DisplayMode::Duplicate)).c_str());

            Assert::AreEqual(L"/internal", std::wstring(ModeSwitchArg(DisplayMode::PcScreen)).c_str());
            Assert::AreEqual(L"/external", std::wstring(ModeSwitchArg(DisplayMode::SecondScreen)).c_str());
            Assert::AreEqual(L"/extend", std::wstring(ModeSwitchArg(DisplayMode::Extend)).c_str());
            Assert::AreEqual(L"/clone", std::wstring(ModeSwitchArg(DisplayMode::Duplicate)).c_str());

            Assert::IsTrue(ModeFromStateValue("internal") == DisplayMode::PcScreen);
            Assert::IsTrue(ModeFromStateValue("EXTERNAL\r\n") == DisplayMode::SecondScreen);
            Assert::IsTrue(ModeFromStateValue(" extend ") == DisplayMode::Extend);
            Assert::IsTrue(ModeFromStateValue("clone") == DisplayMode::Duplicate);
            Assert::IsFalse(ModeFromStateValue("bogus").has_value());
        }

        TEST_METHOD(ClassifyModeAllTopologies)
        {
            const DisplaySnapshot empty{};
            Assert::IsFalse(ClassifyMode(empty).has_value());
            Assert::AreEqual(L"No Display", std::wstring(Summary(empty)).c_str());
            Assert::AreEqual(L"No active monitor detected", FormatMonitorNames(empty).c_str());

            const auto pc = MakePcSnapshot();
            Assert::IsTrue(ClassifyMode(pc) == DisplayMode::PcScreen);
            Assert::AreEqual(L"PC Screen", std::wstring(Summary(pc)).c_str());
            Assert::AreEqual(L"Built-in Display", FormatMonitorNames(pc).c_str());

            const auto second = MakeSecondSnapshot();
            Assert::IsTrue(ClassifyMode(second) == DisplayMode::SecondScreen);
            Assert::AreEqual(L"Second Screen", std::wstring(Summary(second)).c_str());
            Assert::AreEqual(L"DELL U2723QE", FormatMonitorNames(second).c_str());

            const auto extend = MakeExtendSnapshot();
            Assert::IsTrue(ClassifyMode(extend) == DisplayMode::Extend);
            Assert::AreEqual(L"Extend", std::wstring(Summary(extend)).c_str());
            Assert::AreEqual(L"Built-in Display, DELL U2723QE", FormatMonitorNames(extend).c_str());

            const auto duplicate = MakeDuplicateSnapshot();
            Assert::IsTrue(ClassifyMode(duplicate) == DisplayMode::Duplicate);
            Assert::AreEqual(L"Duplicate", std::wstring(Summary(duplicate)).c_str());
            Assert::AreEqual(L"Built-in Display, DELL U2723QE", FormatMonitorNames(duplicate).c_str());

            DisplaySnapshot blankNames{
                .displays = { ActiveDisplay{ .name = L"   ", .internal = true } }
            };
            Assert::AreEqual(L"No active monitor detected", FormatMonitorNames(blankNames).c_str());
        }

        TEST_METHOD(VerifyStateMachineImmediateStabilization)
        {
            VerifyStateMachine sm(DisplayMode::SecondScreen, true);
            Assert::IsTrue(sm.Phase() == VerifyPhase::Switching);

            const auto targetSnap = MakeSecondSnapshot();
            const auto tick1 = sm.Tick(targetSnap, 300);
            Assert::IsTrue(tick1.phase == VerifyPhase::Switching);
            Assert::IsFalse(tick1.shouldRetrySwitch);
            Assert::IsFalse(tick1.shouldRecordMode);
            Assert::IsFalse(tick1.shouldPlaySuccessSound);
            Assert::IsFalse(tick1.shouldPlayFailureSound);
            Assert::IsFalse(tick1.stopTimer);

            const auto tick2 = sm.Tick(targetSnap, 600);
            Assert::IsTrue(tick2.phase == VerifyPhase::Succeeded);
            Assert::IsFalse(tick2.shouldRetrySwitch);
            Assert::IsTrue(tick2.shouldRecordMode);
            Assert::IsTrue(tick2.modeToRecord == DisplayMode::SecondScreen);
            Assert::IsTrue(tick2.shouldPlaySuccessSound);
            Assert::IsFalse(tick2.shouldPlayFailureSound);
            Assert::IsTrue(tick2.stopTimer);

            const auto tick3 = sm.Tick(MakePcSnapshot(), 900);
            Assert::IsTrue(tick3.phase == VerifyPhase::Succeeded);
            Assert::IsFalse(tick3.shouldRecordMode);
            Assert::IsFalse(tick3.shouldPlaySuccessSound);
            Assert::IsFalse(tick3.shouldPlayFailureSound);
            Assert::IsFalse(tick3.stopTimer);
        }

        TEST_METHOD(VerifyStateMachineFlappingResetsStreak)
        {
            VerifyStateMachine sm(DisplayMode::Extend, true);
            const auto extendSnap = MakeExtendSnapshot();
            const auto pcSnap = MakePcSnapshot();

            Assert::IsTrue(sm.Tick(extendSnap, 300).phase == VerifyPhase::Switching);
            Assert::AreEqual(1u, sm.MatchStreak());

            Assert::IsTrue(sm.Tick(pcSnap, 600).phase == VerifyPhase::Switching);
            Assert::AreEqual(0u, sm.MatchStreak());

            Assert::IsTrue(sm.Tick(extendSnap, 900).phase == VerifyPhase::Switching);
            Assert::AreEqual(1u, sm.MatchStreak());

            const auto done = sm.Tick(extendSnap, 1200);
            Assert::IsTrue(done.phase == VerifyPhase::Succeeded);
            Assert::IsTrue(done.shouldRecordMode);
            Assert::IsTrue(done.modeToRecord == DisplayMode::Extend);
            Assert::IsTrue(done.shouldPlaySuccessSound);
            Assert::IsTrue(done.stopTimer);
        }

        TEST_METHOD(VerifyStateMachineRetriesAt3000And6500AndFailsAt10000)
        {
            VerifyStateMachine sm(DisplayMode::SecondScreen, true);
            const auto pcSnap = MakePcSnapshot();

            Assert::IsFalse(sm.Tick(pcSnap, 0).shouldRetrySwitch);
            Assert::IsFalse(sm.Tick(pcSnap, 2999).shouldRetrySwitch);

            const auto retry1 = sm.Tick(pcSnap, 3000);
            Assert::IsTrue(retry1.phase == VerifyPhase::Switching);
            Assert::IsTrue(retry1.shouldRetrySwitch);
            Assert::IsFalse(retry1.stopTimer);

            Assert::IsFalse(sm.Tick(pcSnap, 3300).shouldRetrySwitch);
            Assert::IsFalse(sm.Tick(pcSnap, 6499).shouldRetrySwitch);

            const auto retry2 = sm.Tick(pcSnap, 6500);
            Assert::IsTrue(retry2.phase == VerifyPhase::Switching);
            Assert::IsTrue(retry2.shouldRetrySwitch);
            Assert::IsFalse(retry2.stopTimer);

            Assert::IsFalse(sm.Tick(pcSnap, 9999).shouldRetrySwitch);

            const auto failed = sm.Tick(pcSnap, 10000);
            Assert::IsTrue(failed.phase == VerifyPhase::Failed);
            Assert::IsFalse(failed.shouldRetrySwitch);
            Assert::IsTrue(failed.shouldRecordMode);
            Assert::IsTrue(failed.modeToRecord == DisplayMode::PcScreen);
            Assert::IsFalse(failed.shouldPlaySuccessSound);
            Assert::IsTrue(failed.shouldPlayFailureSound);
            Assert::IsTrue(failed.stopTimer);

            const auto afterFail = sm.Tick(MakeSecondSnapshot(), 10300);
            Assert::IsTrue(afterFail.phase == VerifyPhase::Failed);
            Assert::IsFalse(afterFail.shouldRecordMode);
            Assert::IsFalse(afterFail.shouldPlayFailureSound);

            VerifyStateMachine noSnapSm(DisplayMode::Duplicate, true);
            const auto failedNoSnap = noSnapSm.Tick(std::nullopt, 10000);
            Assert::IsTrue(failedNoSnap.phase == VerifyPhase::Failed);
            Assert::IsFalse(failedNoSnap.shouldRecordMode);
            Assert::IsFalse(failedNoSnap.modeToRecord.has_value());
            Assert::IsTrue(failedNoSnap.shouldPlayFailureSound);
            Assert::IsTrue(failedNoSnap.stopTimer);
        }

        TEST_METHOD(VerifyStateMachineInitialLaunchFailureStartsFailed)
        {
            VerifyStateMachine sm(DisplayMode::SecondScreen, false);
            Assert::IsTrue(sm.Phase() == VerifyPhase::Failed);

            const auto tick = sm.Tick(MakeSecondSnapshot(), 300);
            Assert::IsTrue(tick.phase == VerifyPhase::Failed);
            Assert::IsFalse(tick.shouldRetrySwitch);
            Assert::IsFalse(tick.shouldRecordMode);
            Assert::IsFalse(tick.shouldPlaySuccessSound);
            Assert::IsFalse(tick.shouldPlayFailureSound);
            Assert::IsFalse(tick.stopTimer);
        }

        TEST_METHOD(StateFileRoundTrip)
        {
            ScopedTempDir temp(L"StateRoundTrip");
            const auto stateFile = temp.path / L"display_mode.txt";

            Assert::IsFalse(ReadConfirmedMode(stateFile).has_value());

            const DisplayMode modes[] = {
                DisplayMode::PcScreen,
                DisplayMode::SecondScreen,
                DisplayMode::Extend,
                DisplayMode::Duplicate
            };

            for (const DisplayMode mode : modes)
            {
                Assert::IsTrue(RecordConfirmedMode(mode, stateFile));
                const auto readBack = ReadConfirmedMode(stateFile);
                Assert::IsTrue(readBack.has_value());
                Assert::IsTrue(*readBack == mode);
                Assert::IsFalse(std::filesystem::exists(stateFile.wstring() + L".tmp"));
            }

            WriteAllBytes(stateFile, "  clone\r\n");
            Assert::IsTrue(ReadConfirmedMode(stateFile) == DisplayMode::Duplicate);

            WriteAllBytes(stateFile, "invalid_value");
            Assert::IsFalse(ReadConfirmedMode(stateFile).has_value());
        }

        TEST_METHOD(SettingsJsonDefaultsClampingPreservationAndAtomicSave)
        {
            ScopedTempDir temp(L"SettingsJson");
            const auto settingsFile = temp.path / L"settings.json";

            // Missing file returns defaults.
            const auto missingDefaults = LoadSettings(settingsFile);
            Assert::AreEqual(1, missingDefaults.toggleMode);
            Assert::IsTrue(missingDefaults.playSound);
            Assert::IsTrue(missingDefaults.activationShortcut.win);
            Assert::IsTrue(missingDefaults.activationShortcut.ctrl);
            Assert::IsFalse(missingDefaults.activationShortcut.alt);
            Assert::IsTrue(missingDefaults.activationShortcut.shift);
            Assert::AreEqual(static_cast<uint32_t>(0x44), missingDefaults.activationShortcut.code);
            Assert::AreEqual(L"D", missingDefaults.activationShortcut.key.c_str());

            // Strict RFC-8259 rejections revert to defaults.
            const std::vector<std::string_view> invalidInputs = {
                "{",
                "{\"properties\":{\"toggle_mode\":{\"value\":2},}}",
                "{\"properties\":{\"toggle_mode\":2}} // comment",
                "{'properties':{'toggle_mode':2}}",
                "{\"properties\":{\"toggle_mode\":02}}",
                "{\"properties\":{\"activation_shortcut\":{\"key\":\"A\nB\"}}}",
                "{\"properties\":{\"toggle_mode\":2}} trailing"
            };
            for (const auto bad : invalidInputs)
            {
                const auto parsed = ParseSettingsJson(bad);
                Assert::AreEqual(1, parsed.toggleMode);
                Assert::IsTrue(parsed.playSound);
                Assert::AreEqual(static_cast<uint32_t>(0x44), parsed.activationShortcut.code);
            }

            // BOM tolerance + clamping + wrapped values.
            const std::string bomLow = "\xEF\xBB\xBF{\"properties\":{\"toggle_mode\":{\"value\":0},\"play_sound\":{\"value\":false}}}";
            const auto parsedLow = ParseSettingsJson(bomLow);
            Assert::AreEqual(1, parsedLow.toggleMode);
            Assert::IsFalse(parsedLow.playSound);

            const auto parsedHigh = ParseSettingsJson("{\"properties\":{\"toggle_mode\":{\"value\":9},\"play_sound\":true}}");
            Assert::AreEqual(3, parsedHigh.toggleMode);
            Assert::IsTrue(parsedHigh.playSound);

            // Preservation of unrelated top-level and properties keys + atomic save.
            const std::string existing =
                "{\n"
                "  \"version\": \"1.0\",\n"
                "  \"name\": \"DisplayToggle\",\n"
                "  \"custom_top\": \"keep-me\",\n"
                "  \"properties\": {\n"
                "    \"unrelated_prop\": { \"value\": 42 },\n"
                "    \"toggle_mode\": { \"value\": 1 },\n"
                "    \"play_sound\": { \"value\": true }\n"
                "  }\n"
                "}\n";
            WriteAllBytes(settingsFile, existing);

            DisplayToggleSettings updated;
            updated.toggleMode = 9; // should clamp to 3 on save
            updated.playSound = false;
            updated.activationShortcut.win = true;
            updated.activationShortcut.ctrl = false;
            updated.activationShortcut.alt = true;
            updated.activationShortcut.shift = true;
            updated.activationShortcut.code = 0x54;
            updated.activationShortcut.key = L"T";

            Assert::IsTrue(SaveSettings(updated, settingsFile));
            Assert::IsFalse(std::filesystem::exists(settingsFile.wstring() + L".tmp"));

            const std::string savedBytes = ReadAllBytes(settingsFile);
            Assert::IsTrue(savedBytes.find("\"custom_top\": \"keep-me\"") != std::string::npos);
            Assert::IsTrue(savedBytes.find("\"unrelated_prop\"") != std::string::npos);
            Assert::IsTrue(savedBytes.find("42") != std::string::npos);

            const auto reloaded = LoadSettings(settingsFile);
            Assert::AreEqual(3, reloaded.toggleMode);
            Assert::IsFalse(reloaded.playSound);
            Assert::IsTrue(reloaded.activationShortcut.win);
            Assert::IsFalse(reloaded.activationShortcut.ctrl);
            Assert::IsTrue(reloaded.activationShortcut.alt);
            Assert::IsTrue(reloaded.activationShortcut.shift);
            Assert::AreEqual(static_cast<uint32_t>(0x54), reloaded.activationShortcut.code);
            Assert::AreEqual(L"T", reloaded.activationShortcut.key.c_str());
        }
    };
}
