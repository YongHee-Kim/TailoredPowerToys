// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "CppUnitTest.h"

#include "DdcController.h"
#include "DisplayModels.h"
#include "LinkedBrightness.h"
#include "MccsCapabilitiesParser.h"
#include "MonitorManager.h"
#include "PowerDisplaySettings.h"
#include "VcpCodes.h"

#include <Windows.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace PowerDisplayCore;

namespace
{
    std::filesystem::path MakeTempDir(const wchar_t* tag)
    {
        const auto dir = std::filesystem::temp_directory_path() /
            (std::wstring(L"PowerDisplayUnitTests_") + tag + L"_" + std::to_wstring(GetCurrentProcessId()));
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

    MonitorState MakeMonitor(
        const wchar_t* id,
        MonitorBackend backend,
        bool brightnessSupported,
        uint32_t currentBrightness,
        uint32_t maxBrightness = 100)
    {
        MonitorState state;
        state.id = id;
        state.backend = backend;
        state.brightness.code = kVcpBrightness;
        state.brightness.supported = brightnessSupported;
        state.brightness.currentValue = currentBrightness;
        state.brightness.maxValue = maxBrightness;
        return state;
    }
}

namespace PowerDisplayUnitTests
{
    TEST_CLASS(MccsCapabilitiesParserTests)
    {
    public:
        TEST_METHOD(ParsesFullMccsStringWithNestedParens)
        {
            constexpr std::string_view caps =
                "(prot(monitor)type(lcd)vcp(10 12 14(01 04 05 08 0B) 60(0F 11 12) 62 D6(01 04 05))mswhql(1))";
            const auto parsed = ParseMccsCapabilities(caps);

            Assert::AreEqual<size_t>(6, parsed.codes.size());
            Assert::AreEqual<int>(0x10, parsed.codes[0]);
            Assert::AreEqual<int>(0x12, parsed.codes[1]);
            Assert::AreEqual<int>(0x14, parsed.codes[2]);
            Assert::AreEqual<int>(0x60, parsed.codes[3]);
            Assert::AreEqual<int>(0x62, parsed.codes[4]);
            Assert::AreEqual<int>(0xD6, parsed.codes[5]);
            Assert::IsTrue(parsed.Supports(kVcpBrightness));
            Assert::IsTrue(parsed.Supports(kVcpPowerMode));
            Assert::IsFalse(parsed.Supports(0x87));

            const auto& colorValues = parsed.discreteValues.at(kVcpColorPreset);
            Assert::AreEqual<size_t>(5, colorValues.size());
            Assert::AreEqual<uint32_t>(0x01, colorValues[0]);
            Assert::AreEqual<uint32_t>(0x0B, colorValues[4]);

            const auto& inputValues = parsed.discreteValues.at(kVcpInputSource);
            Assert::AreEqual<size_t>(3, inputValues.size());
            Assert::AreEqual<uint32_t>(0x0F, inputValues[0]);
            Assert::AreEqual<uint32_t>(0x12, inputValues[2]);
        }

        TEST_METHOD(ParsesLowercaseDuplicatesAndNestedGroupsInsideVcp)
        {
            constexpr std::wstring_view caps =
                L"(VCP(10 14(01 0b 0B) 10 60(0f (nested 99) 11) 14(05 0b)))";
            const auto parsed = ParseMccsCapabilities(caps);

            Assert::AreEqual<size_t>(3, parsed.codes.size());
            Assert::AreEqual<int>(0x10, parsed.codes[0]);
            Assert::AreEqual<int>(0x14, parsed.codes[1]);
            Assert::AreEqual<int>(0x60, parsed.codes[2]);

            const auto& colorValues = parsed.discreteValues.at(0x14);
            Assert::AreEqual<size_t>(3, colorValues.size());
            Assert::AreEqual<uint32_t>(0x01, colorValues[0]);
            Assert::AreEqual<uint32_t>(0x0B, colorValues[1]);
            Assert::AreEqual<uint32_t>(0x05, colorValues[2]);

            const auto& inputValues = parsed.discreteValues.at(0x60);
            Assert::AreEqual<size_t>(2, inputValues.size());
            Assert::AreEqual<uint32_t>(0x0F, inputValues[0]);
            Assert::AreEqual<uint32_t>(0x11, inputValues[1]);
        }

        TEST_METHOD(HandlesEmptyTruncatedAndMalformedInputsSafely)
        {
            Assert::IsTrue(ParseMccsCapabilities(std::string_view{}).codes.empty());
            Assert::IsTrue(ParseMccsCapabilities("(prot(monitor)type(lcd))").codes.empty());
            Assert::IsTrue(ParseMccsCapabilities("myvcp(10 12)").codes.empty());
            Assert::IsTrue(ParseMccsCapabilities("vcp(ZZZ ### ((nested)))").codes.empty());

            const auto truncated = ParseMccsCapabilities("(vcp(10 12 14(01 04");
            Assert::AreEqual<size_t>(3, truncated.codes.size());
            Assert::IsTrue(truncated.Supports(0x10));
            Assert::IsTrue(truncated.Supports(0x12));
            Assert::IsTrue(truncated.Supports(0x14));
            Assert::AreEqual<size_t>(2, truncated.discreteValues.at(0x14).size());
        }
    };

    TEST_CLASS(VcpCodesTests)
    {
    public:
        TEST_METHOD(ReturnsStandardVcpCodeNames)
        {
            Assert::AreEqual(L"Brightness", GetVcpCodeName(kVcpBrightness).data());
            Assert::AreEqual(L"Contrast", GetVcpCodeName(kVcpContrast).data());
            Assert::AreEqual(L"Select Color Preset", GetVcpCodeName(kVcpColorPreset).data());
            Assert::AreEqual(L"Input Source", GetVcpCodeName(kVcpInputSource).data());
            Assert::AreEqual(L"Audio Speaker Volume", GetVcpCodeName(kVcpVolume).data());
            Assert::AreEqual(L"Power Mode", GetVcpCodeName(kVcpPowerMode).data());
            Assert::AreEqual(L"Unknown", GetVcpCodeName(0xFE).data());
        }

        TEST_METHOD(ReturnsPresetInputPowerValueNamesAndHexFallback)
        {
            Assert::AreEqual(std::wstring(L"sRGB"), GetVcpValueName(kVcpColorPreset, 0x01));
            Assert::AreEqual(std::wstring(L"Native"), GetVcpValueName(kVcpColorPreset, 0x02));
            Assert::AreEqual(std::wstring(L"5000K"), GetVcpValueName(kVcpColorPreset, 0x04));
            Assert::AreEqual(std::wstring(L"6500K"), GetVcpValueName(kVcpColorPreset, 0x05));
            Assert::AreEqual(std::wstring(L"7500K"), GetVcpValueName(kVcpColorPreset, 0x06));
            Assert::AreEqual(std::wstring(L"9300K"), GetVcpValueName(kVcpColorPreset, 0x08));
            Assert::AreEqual(std::wstring(L"User 1"), GetVcpValueName(kVcpColorPreset, 0x0B));
            Assert::AreEqual(std::wstring(L"User 2"), GetVcpValueName(kVcpColorPreset, 0x0C));
            Assert::AreEqual(std::wstring(L"User 3"), GetVcpValueName(kVcpColorPreset, 0x0D));

            Assert::AreEqual(std::wstring(L"VGA-1"), GetVcpValueName(kVcpInputSource, 0x01));
            Assert::AreEqual(std::wstring(L"DVI-1"), GetVcpValueName(kVcpInputSource, 0x03));
            Assert::AreEqual(std::wstring(L"DisplayPort-1"), GetVcpValueName(kVcpInputSource, 0x0F));
            Assert::AreEqual(std::wstring(L"DisplayPort-2"), GetVcpValueName(kVcpInputSource, 0x10));
            Assert::AreEqual(std::wstring(L"HDMI-1"), GetVcpValueName(kVcpInputSource, 0x11));
            Assert::AreEqual(std::wstring(L"HDMI-2"), GetVcpValueName(kVcpInputSource, 0x12));
            Assert::AreEqual(std::wstring(L"HDMI-3"), GetVcpValueName(kVcpInputSource, 0x13));
            Assert::AreEqual(std::wstring(L"USB-C"), GetVcpValueName(kVcpInputSource, 0x1B));

            Assert::AreEqual(std::wstring(L"On"), GetVcpValueName(kVcpPowerMode, 0x01));
            Assert::AreEqual(std::wstring(L"Standby"), GetVcpValueName(kVcpPowerMode, 0x04));
            Assert::AreEqual(std::wstring(L"Off"), GetVcpValueName(kVcpPowerMode, 0x05));

            Assert::AreEqual(std::wstring(L"0x1A"), GetVcpValueName(kVcpInputSource, 0x1A));
            Assert::AreEqual(std::wstring(L"0x05"), GetVcpValueName(kVcpBrightness, 0x05));
        }

        TEST_METHOD(NormalizesAndScalesWithRoundingClampingAndZeroMax)
        {
            Assert::AreEqual(0, NormalizeToPercent(50, 0));
            Assert::AreEqual(0U, ScaleFromPercent(50, 0));

            Assert::AreEqual(100, NormalizeToPercent(150, 100));
            Assert::AreEqual(0, NormalizeToPercent(0, 255));
            Assert::AreEqual(50, NormalizeToPercent(128, 255));
            Assert::AreEqual(50, NormalizeToPercent(1, 2));
            Assert::AreEqual(2, NormalizeToPercent(3, 200));

            Assert::AreEqual(0U, ScaleFromPercent(-10, 255));
            Assert::AreEqual(255U, ScaleFromPercent(150, 255));
            Assert::AreEqual(128U, ScaleFromPercent(50, 255));
            Assert::AreEqual(100U, ScaleFromPercent(100, 100));
            Assert::AreEqual(0U, ScaleFromPercent(0, 100));
        }
    };

    TEST_CLASS(LinkedBrightnessTests)
    {
    public:
        TEST_METHOD(PropagatesDeltaClampsSkipsExcludedAndUncontrollable)
        {
            const std::vector<MonitorState> monitors = {
                MakeMonitor(L"mon-a", MonitorBackend::DdcCi, true, 50, 100),
                MakeMonitor(L"mon-b", MonitorBackend::Wmi, true, 85, 100),
                MakeMonitor(L"mon-c", MonitorBackend::DdcCi, true, 10, 100),
                MakeMonitor(L"mon-d", MonitorBackend::Unknown, true, 40, 100),
                MakeMonitor(L"mon-e", MonitorBackend::DdcCi, false, 40, 100),
                MakeMonitor(L"mon-f", MonitorBackend::DdcCi, true, 128, 255)
            };

            const std::vector<std::wstring> excluded = { L"mon-c" };

            // +30 delta from mon-a (50 -> 80)
            const auto upPlan = PlanLinkedBrightness(monitors, excluded, L"mon-a", 80);
            Assert::AreEqual<size_t>(2, upPlan.size());
            Assert::AreEqual(std::wstring(L"mon-b"), upPlan[0].first);
            Assert::AreEqual(100, upPlan[0].second); // 85 + 30 clamped to 100
            Assert::AreEqual(std::wstring(L"mon-f"), upPlan[1].first);
            Assert::AreEqual(80, upPlan[1].second);  // 50 + 30 = 80

            // -40 delta from mon-a (50 -> 10)
            const auto downPlan = PlanLinkedBrightness(monitors, {}, L"mon-a", 10);
            Assert::AreEqual<size_t>(3, downPlan.size());
            Assert::AreEqual(45, downPlan[0].second); // 85 - 40
            Assert::AreEqual(0, downPlan[1].second);  // 10 - 40 clamped to 0
            Assert::AreEqual(10, downPlan[2].second); // 50 - 40

            // Excluded source produces empty plan
            Assert::IsTrue(PlanLinkedBrightness(monitors, { L"mon-a" }, L"mon-a", 90).empty());
            // Unknown source produces empty plan
            Assert::IsTrue(PlanLinkedBrightness(monitors, {}, L"missing", 90).empty());
        }

        TEST_METHOD(WheelDeltaAccumulatorHandlesSignedPartialDeltasAndClamping)
        {
            WheelDeltaAccumulator clampedLow(0);
            Assert::AreEqual(1, clampedLow.GetIncrement());

            WheelDeltaAccumulator clampedHigh(99);
            Assert::AreEqual(25, clampedHigh.GetIncrement());

            WheelDeltaAccumulator acc(7);
            Assert::AreEqual(0, acc.AddDelta(60));
            Assert::AreEqual(60, acc.GetPendingDelta());
            Assert::AreEqual(7, acc.AddDelta(60));
            Assert::AreEqual(0, acc.GetPendingDelta());

            Assert::AreEqual(-14, acc.AddDelta(-240));
            Assert::AreEqual(0, acc.AddDelta(-90));
            Assert::AreEqual(-90, acc.GetPendingDelta());
            Assert::AreEqual(-7, acc.AddDelta(-30));
            Assert::AreEqual(0, acc.GetPendingDelta());

            acc.SetIncrement(10);
            Assert::AreEqual(10, acc.AddDelta(150));
            Assert::AreEqual(30, acc.GetPendingDelta());
            acc.Reset();
            Assert::AreEqual(0, acc.GetPendingDelta());
        }
    };

    TEST_CLASS(PowerDisplaySettingsTests)
    {
    public:
        TEST_METHOD(ReturnsDefaultsForMissingEmptyAndMalformedJson)
        {
            ScopedTempDir tmp(L"missing");
            const auto missing = LoadPowerDisplaySettings(tmp.path / L"does_not_exist.json");
            Assert::IsTrue(missing.activationShortcut.win);
            Assert::IsTrue(missing.activationShortcut.ctrl);
            Assert::IsFalse(missing.activationShortcut.alt);
            Assert::IsTrue(missing.activationShortcut.shift);
            Assert::AreEqual<uint32_t>(0x50, missing.activationShortcut.code);
            Assert::AreEqual(std::wstring(L"P"), missing.activationShortcut.key);
            Assert::AreEqual(5, missing.monitorRefreshDelay);
            Assert::AreEqual(5, missing.mouseWheelIncrement);
            Assert::AreEqual(0, missing.mouseWheelControlMode);
            Assert::IsFalse(missing.restoreSettingsOnStartup);
            Assert::IsFalse(missing.maxCompatibilityMode);
            Assert::IsTrue(missing.showSystemTrayIcon);
            Assert::IsTrue(missing.showProfileSwitcher);
            Assert::IsTrue(missing.showIdentifyMonitorsButton);
            Assert::IsFalse(missing.linkedLevelsActive);
            Assert::IsTrue(missing.excludedFromSyncMonitorIds.empty());

            Assert::AreEqual(5, ParseSettingsJson("").monitorRefreshDelay);
            Assert::AreEqual(5, ParseSettingsJson("{not json").monitorRefreshDelay);
            // Strict RFC-8259 rejections: trailing comma, leading zero, single quotes, lone surrogate
            Assert::AreEqual(5, ParseSettingsJson(R"({"properties":{"monitor_refresh_delay":{"value":12},}})").monitorRefreshDelay);
            Assert::AreEqual(5, ParseSettingsJson(R"({"properties":{"monitor_refresh_delay":{"value":01}}})").monitorRefreshDelay);
            Assert::AreEqual(5, ParseSettingsJson("{'properties':{'monitor_refresh_delay':{'value':12}}}").monitorRefreshDelay);
            Assert::AreEqual(5, ParseSettingsJson(R"({"properties":{"activation_shortcut":{"key":"\uD800"},"monitor_refresh_delay":{"value":12}}})").monitorRefreshDelay);
        }

        TEST_METHOD(RoundTripsClampsHandlesBomAndPreservesUnrelatedKeys)
        {
            const std::string existing =
                "\xEF\xBB\xBF"
                R"({
  "version": "2.0",
  "name": "PowerDisplay",
  "customTopLevel": { "keep": true, "count": 42 },
  "properties": {
    "unrelatedProp": { "value": "preserve-me" },
    "monitor_refresh_delay": { "value": 99, "extraMeta": "abc" },
    "mouse_wheel_increment": { "value": 0 },
    "mouse_wheel_control_mode": { "value": 9 },
    "activation_shortcut": { "win": false, "ctrl": true, "alt": true, "shift": false, "code": 68, "key": "D", "extra": 1 }
  }
})";

            auto loaded = ParseSettingsJson(existing);
            Assert::AreEqual(30, loaded.monitorRefreshDelay);
            Assert::AreEqual(1, loaded.mouseWheelIncrement);
            Assert::AreEqual(3, loaded.mouseWheelControlMode);
            Assert::IsFalse(loaded.activationShortcut.win);
            Assert::IsTrue(loaded.activationShortcut.alt);
            Assert::AreEqual<uint32_t>(68, loaded.activationShortcut.code);
            Assert::AreEqual(std::wstring(L"D"), loaded.activationShortcut.key);

            loaded.monitorRefreshDelay = 12;
            loaded.mouseWheelIncrement = 8;
            loaded.mouseWheelControlMode = 2;
            loaded.restoreSettingsOnStartup = true;
            loaded.maxCompatibilityMode = true;
            loaded.showSystemTrayIcon = false;
            loaded.showProfileSwitcher = false;
            loaded.showIdentifyMonitorsButton = false;
            loaded.linkedLevelsActive = true;
            loaded.excludedFromSyncMonitorIds = { L"\\\\?\\DISPLAY#1", L"\\\\?\\DISPLAY#2" };

            const std::string savedJson = SerializeSettingsJson(loaded, existing);
            Assert::IsTrue(savedJson.find("\"customTopLevel\"") != std::string::npos);
            Assert::IsTrue(savedJson.find("\"preserve-me\"") != std::string::npos);
            Assert::IsTrue(savedJson.find("\"extraMeta\"") != std::string::npos);
            Assert::IsTrue(savedJson.find("\"2.0\"") != std::string::npos);

            const auto reloaded = ParseSettingsJson(savedJson);
            Assert::AreEqual(12, reloaded.monitorRefreshDelay);
            Assert::AreEqual(8, reloaded.mouseWheelIncrement);
            Assert::AreEqual(2, reloaded.mouseWheelControlMode);
            Assert::IsTrue(reloaded.restoreSettingsOnStartup);
            Assert::IsTrue(reloaded.maxCompatibilityMode);
            Assert::IsFalse(reloaded.showSystemTrayIcon);
            Assert::IsFalse(reloaded.showProfileSwitcher);
            Assert::IsFalse(reloaded.showIdentifyMonitorsButton);
            Assert::IsTrue(reloaded.linkedLevelsActive);
            Assert::AreEqual<size_t>(2, reloaded.excludedFromSyncMonitorIds.size());
            Assert::AreEqual(std::wstring(L"\\\\?\\DISPLAY#1"), reloaded.excludedFromSyncMonitorIds[0]);
            Assert::AreEqual(std::wstring(L"\\\\?\\DISPLAY#2"), reloaded.excludedFromSyncMonitorIds[1]);
        }

        TEST_METHOD(AtomicFileWriteReadRoundTripsAndLeavesNoTmpFile)
        {
            ScopedTempDir tmp(L"atomic");
            const auto settingsPath = tmp.path / L"nested" / L"settings.json";
            Assert::IsTrue(WriteFileAtomically(settingsPath, R"({"version":"1.0","name":"PowerDisplay","keep":"yes","properties":{"other":7}})"));

            PowerDisplaySettings settings;
            settings.monitorRefreshDelay = 15;
            settings.mouseWheelIncrement = 10;
            settings.mouseWheelControlMode = 3;
            settings.linkedLevelsActive = true;
            settings.excludedFromSyncMonitorIds = { L"id-1" };

            Assert::IsTrue(SavePowerDisplaySettings(settings, settingsPath));
            std::filesystem::path tmpPath = settingsPath;
            tmpPath += L".tmp";
            Assert::IsFalse(std::filesystem::exists(tmpPath));

            const std::string raw = ReadAllBytes(settingsPath);
            Assert::IsTrue(raw.find("\"keep\": \"yes\"") != std::string::npos);
            Assert::IsTrue(raw.find("\"other\": 7") != std::string::npos);

            const auto loaded = LoadPowerDisplaySettings(settingsPath);
            Assert::AreEqual(15, loaded.monitorRefreshDelay);
            Assert::AreEqual(10, loaded.mouseWheelIncrement);
            Assert::AreEqual(3, loaded.mouseWheelControlMode);
            Assert::IsTrue(loaded.linkedLevelsActive);
            Assert::AreEqual<size_t>(1, loaded.excludedFromSyncMonitorIds.size());
            Assert::AreEqual(std::wstring(L"id-1"), loaded.excludedFromSyncMonitorIds[0]);
        }

        TEST_METHOD(HandlesUnicodeEscapesAndSurrogatePairs)
        {
            const std::string json = R"({"properties":{"activation_shortcut":{"key":"\u0050\uD83D\uDE00"}}})";
            const auto parsed = ParseSettingsJson(json);
            Assert::IsTrue(parsed.activationShortcut.key.size() == 3);
            Assert::AreEqual(L'P', parsed.activationShortcut.key[0]);
            Assert::AreEqual(static_cast<wchar_t>(0xD83D), parsed.activationShortcut.key[1]);
            Assert::AreEqual(static_cast<wchar_t>(0xDE00), parsed.activationShortcut.key[2]);
        }
    };

    TEST_CLASS(PowerDisplayProfileTests)
    {
    public:
        TEST_METHOD(ValidatesAndRoundTripsProfilesWrapperAndBareArray)
        {
            PowerDisplayProfile empty;
            Assert::IsFalse(empty.IsValid());

            PowerDisplayProfile whitespace;
            whitespace.name = L"   ";
            whitespace.id = 1;
            Assert::IsFalse(whitespace.IsValid());

            PowerDisplayProfile negativeId;
            negativeId.name = L"Bad";
            negativeId.id = -1;
            Assert::IsFalse(negativeId.IsValid());

            PowerDisplayProfile work;
            work.name = L"Work";
            work.id = 1;
            work.createdDate = L"2026-01-01T00:00:00Z";
            work.lastModified = L"2026-01-02T00:00:00Z";
            ProfileMonitorSetting s1;
            s1.monitorId = L"mon-1";
            s1.brightness = 75;
            s1.contrast = std::nullopt;
            s1.volume = 30;
            s1.colorTemperatureVcp = 0x05;
            work.monitorSettings.push_back(s1);
            Assert::IsTrue(work.IsValid());

            const std::string serialized = SerializeProfilesJson({ work });
            Assert::IsTrue(serialized.find("\"profiles\"") != std::string::npos);

            const auto fromWrapped = ParseProfilesJson(serialized);
            Assert::AreEqual<size_t>(1, fromWrapped.size());
            Assert::AreEqual(std::wstring(L"Work"), fromWrapped[0].name);
            Assert::AreEqual(1, fromWrapped[0].id);
            Assert::AreEqual<size_t>(1, fromWrapped[0].monitorSettings.size());
            Assert::AreEqual(75, fromWrapped[0].monitorSettings[0].brightness.value());
            Assert::IsFalse(fromWrapped[0].monitorSettings[0].contrast.has_value());
            Assert::AreEqual(30, fromWrapped[0].monitorSettings[0].volume.value());
            Assert::AreEqual(0x05, fromWrapped[0].monitorSettings[0].colorTemperatureVcp.value());

            const std::string bareArray = R"([
  { "name": "", "id": 1 },
  "not-an-object",
  { "name": "BadId", "id": -5 },
  {
    "name": "Night",
    "id": 2,
    "monitorSettings": [
      { "monitorId": "", "brightness": 10 },
      { "monitorId": "mon-2", "brightness": 20, "contrast": null, "volume": null, "colorTemperatureVcp": 4 }
    ],
    "createdDate": "2026-02-01",
    "lastModified": "2026-02-02"
  }
])";
            const auto fromBare = ParseProfilesJson(bareArray);
            Assert::AreEqual<size_t>(1, fromBare.size());
            Assert::AreEqual(std::wstring(L"Night"), fromBare[0].name);
            Assert::AreEqual(2, fromBare[0].id);
            Assert::AreEqual<size_t>(1, fromBare[0].monitorSettings.size());
            Assert::AreEqual(std::wstring(L"mon-2"), fromBare[0].monitorSettings[0].monitorId);
            Assert::AreEqual(20, fromBare[0].monitorSettings[0].brightness.value());
            Assert::IsFalse(fromBare[0].monitorSettings[0].contrast.has_value());
            Assert::IsFalse(fromBare[0].monitorSettings[0].volume.has_value());
            Assert::AreEqual(4, fromBare[0].monitorSettings[0].colorTemperatureVcp.value());

            ScopedTempDir tmp(L"profiles");
            const auto profilesPath = tmp.path / L"profiles.json";
            Assert::IsTrue(SavePowerDisplayProfiles({ work }, profilesPath));
            const auto loaded = LoadPowerDisplayProfiles(profilesPath);
            Assert::AreEqual<size_t>(1, loaded.size());
            Assert::AreEqual(std::wstring(L"Work"), loaded[0].name);
        }
    };

    TEST_CLASS(MonitorManagerSmokeTests)
    {
    public:
        TEST_METHOD(DiscoverMonitorsDoesNotThrowOrCrash)
        {
            DdcController::ReleaseCachedHandles();
            MonitorManager manager;
            const auto monitors = manager.DiscoverMonitors(false);
            for (const auto& mon : monitors)
            {
                Assert::IsFalse(mon.inputSource.supported);
                Assert::IsFalse(mon.powerMode.supported);
            }
            const auto cached = manager.GetCachedMonitors();
            Assert::AreEqual(monitors.size(), cached.size());
            Assert::IsFalse(manager.SetBrightness(L"non-existent-monitor-id", 50));
            Assert::IsFalse(manager.SetContrast(L"non-existent-monitor-id", 50));
            Assert::IsFalse(manager.SetVolume(L"non-existent-monitor-id", 50));
            Assert::IsFalse(manager.SetVcpRaw(L"non-existent-monitor-id", kVcpColorPreset, 0x05));

            DdcController::ReleaseCachedHandles();
            const auto rediscovered = manager.DiscoverMonitors(false);
            Assert::AreEqual(rediscovered.size(), manager.GetCachedMonitors().size());
        }
    };
}
