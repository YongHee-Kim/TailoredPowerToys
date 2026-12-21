#include "pch.h"

#include "SettingsModel.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace SettingsGui;

namespace
{
    struct ScopedTempDir
    {
        std::filesystem::path path;

        explicit ScopedTempDir(const wchar_t* prefix)
        {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            const DWORD pid = GetCurrentProcessId();
            path = std::filesystem::temp_directory_path() /
                   (std::wstring(prefix) + L"_" + std::to_wstring(pid) + L"_" + std::to_wstring(stamp));
            std::error_code ec;
            std::filesystem::create_directories(path, ec);
        }

        ~ScopedTempDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    };

    constexpr bool HasUtf8Bom(std::string_view text) noexcept
    {
        return text.size() >= 3 &&
               static_cast<unsigned char>(text[0]) == 0xEFU &&
               static_cast<unsigned char>(text[1]) == 0xBBU &&
               static_cast<unsigned char>(text[2]) == 0xBFU;
    }
}

namespace SettingsUIUnitTests
{
    TEST_CLASS(SettingsModelTests)
    {
    public:
        TEST_METHOD(GridConstantsAreFiveByFive)
        {
            Assert::AreEqual(5, kGridRows);
            Assert::AreEqual(5, kGridCols);
            Assert::AreEqual(25, kGridSlotCount);
            Assert::AreEqual(10, kModuleCount);
        }

        TEST_METHOD(DefaultCatalogMatchesExact25Slots)
        {
            const auto slots = BuildDefaultGridSlots();

            struct ExpectedSlot
            {
                const wchar_t* displayName;
                const wchar_t* settingsKey;
                const wchar_t* dllFileName;
            };

            constexpr std::array<ExpectedSlot, 10> expected = { {
                { L"Always On Top", L"AlwaysOnTop", L"PowerToys.AlwaysOnTopModuleInterface.dll" },
                { L"Grab And Move", L"GrabAndMove", L"PowerToys.GrabAndMoveModuleInterface.dll" },
                { L"Shortcut Guide", L"Shortcut Guide", L"PowerToys.ShortcutGuideModuleInterface.dll" },
                { L"Awake", L"Awake", L"PowerToys.AwakeModuleInterface.dll" },
                { L"Color Picker", L"ColorPicker", L"PowerToys.ColorPicker.dll" },
                { L"File Explorer Add-ons", L"File Explorer", L"PowerToys.powerpreview.dll" },
                { L"Power Display", L"PowerDisplay", L"PowerToys.PowerDisplayModuleInterface.dll" },
                { L"Mouse Without Borders", L"MouseWithoutBorders", L"PowerToys.MouseWithoutBordersModuleInterface.dll" },
                { L"Display Toggle", L"DisplayToggle", L"PowerToys.DisplayToggleModuleInterface.dll" },
                { L"PowerRename", L"PowerRename", L"PowerToys.PowerRenameExt.dll" }
            } };

            for (size_t i = 0; i < expected.size(); ++i)
            {
                Assert::IsTrue(slots[i].occupied);
                Assert::AreEqual(expected[i].displayName, slots[i].displayName.c_str());
                Assert::AreEqual(expected[i].settingsKey, slots[i].settingsKey.c_str());
                Assert::AreEqual(expected[i].dllFileName, slots[i].dllFileName.c_str());
                const bool expectedDefault = (i != 7); // MouseWithoutBorders defaults off
                Assert::AreEqual(expectedDefault, slots[i].defaultEnabled);
                Assert::AreEqual(expectedDefault, slots[i].enabled);
                Assert::IsFalse(slots[i].built);
            }

            for (size_t i = expected.size(); i < slots.size(); ++i)
            {
                Assert::IsFalse(slots[i].occupied);
                Assert::IsTrue(slots[i].displayName.empty());
                Assert::IsTrue(slots[i].settingsKey.empty());
                Assert::IsTrue(slots[i].dllFileName.empty());
                Assert::IsFalse(slots[i].built);
            }
        }

        TEST_METHOD(ApplyEnabledStatesUsesModuleDefaultsOnMissingEmptyOrMalformedJson)
        {
            const std::array<std::string_view, 8> inputs = {
                "",
                "   \r\n\t ",
                "{invalid",
                "{\"enabled\":{\"AlwaysOnTop\":false,}}",
                "{\"enabled\":{\"AlwaysOnTop\":01}}",
                "{\"enabled\":{\"AlwaysOnTop\":\"\\uD800\"}}",
                "[false,true]",
                "{\"other\":123}"
            };

            for (const auto input : inputs)
            {
                auto slots = BuildDefaultGridSlots();
                slots[0].enabled = false;
                slots[3].enabled = false;
                slots[7].enabled = true;

                ApplyEnabledStatesFromJson(slots, input);

                for (size_t i = 0; i < 10; ++i)
                {
                    if (i == 7)
                    {
                        Assert::IsFalse(slots[i].enabled); // MouseWithoutBorders defaults off
                    }
                    else
                    {
                        Assert::IsTrue(slots[i].enabled);
                    }
                }
            }
        }

        TEST_METHOD(ApplyEnabledStatesHandlesPartialAndSpacedKeys)
        {
            constexpr std::string_view json =
                R"({
  "enabled": {
    "AlwaysOnTop": false,
    "Shortcut Guide": false,
    "Awake": true,
    "File Explorer": false,
    "ColorPicker": "not-a-bool",
    "MouseWithoutBorders": true
  }
})";

            auto slots = BuildDefaultGridSlots();
            ApplyEnabledStatesFromJson(slots, json);

            Assert::IsFalse(slots[0].enabled); // AlwaysOnTop
            Assert::IsTrue(slots[1].enabled);  // GrabAndMove (missing -> default true)
            Assert::IsFalse(slots[2].enabled); // Shortcut Guide
            Assert::IsTrue(slots[3].enabled);  // Awake
            Assert::IsTrue(slots[4].enabled);  // ColorPicker (non-bool -> default true)
            Assert::IsFalse(slots[5].enabled); // File Explorer
            Assert::IsTrue(slots[6].enabled);  // PowerDisplay (missing -> default true)
            Assert::IsTrue(slots[7].enabled);  // MouseWithoutBorders (explicit true overrides default false)
        }

        TEST_METHOD(ToggleModulePreservesUnrelatedKeysAndValuesWithFidelity)
        {
            constexpr std::string_view existing =
                "{\n"
                "  \"startup\": true,\n"
                "  \"theme\": \"dark\",\n"
                "  \"greeting\": \"hello \\\"world\\\" \\n line2\",\n"
                "  \"unicode\": \"한국어 테스트\",\n"
                "  \"count\": 42,\n"
                "  \"ratio\": 1.50,\n"
                "  \"bigInt\": 9007199254740993,\n"
                "  \"negExp\": -2.5e-3,\n"
                "  \"emptyVal\": null,\n"
                "  \"items\": [1, \"two\", true, null, {\"k\": \"v\"}],\n"
                "  \"nested\": {\n"
                "    \"flag\": false,\n"
                "    \"sub\": {\"id\": 7}\n"
                "  },\n"
                "  \"enabled\": {\n"
                "    \"AlwaysOnTop\": true,\n"
                "    \"Shortcut Guide\": true,\n"
                "    \"File Explorer\": false,\n"
                "    \"FutureModule\": false\n"
                "  }\n"
                "}\n";

            const std::string updated1 = ToggleModuleInJson(existing, L"Shortcut Guide", false);
            Assert::IsFalse(HasUtf8Bom(updated1));
            Assert::IsFalse(updated1.empty());
            Assert::AreEqual('\n', updated1.back());

            Assert::IsTrue(updated1.find("\"startup\": true") != std::string::npos);
            Assert::IsTrue(updated1.find("\"theme\": \"dark\"") != std::string::npos);
            Assert::IsTrue(updated1.find("\"greeting\": \"hello \\\"world\\\" \\n line2\"") != std::string::npos);
            Assert::IsTrue(updated1.find("\"unicode\": \"한국어 테스트\"") != std::string::npos);
            Assert::IsTrue(updated1.find("\"count\": 42") != std::string::npos);
            Assert::IsTrue(updated1.find("\"ratio\": 1.50") != std::string::npos);
            Assert::IsTrue(updated1.find("\"bigInt\": 9007199254740993") != std::string::npos);
            Assert::IsTrue(updated1.find("\"negExp\": -2.5e-3") != std::string::npos);
            Assert::IsTrue(updated1.find("\"emptyVal\": null") != std::string::npos);
            Assert::IsTrue(updated1.find("\"FutureModule\": false") != std::string::npos);
            Assert::IsTrue(updated1.find("\"AlwaysOnTop\": true") != std::string::npos);
            Assert::IsTrue(updated1.find("\"Shortcut Guide\": false") != std::string::npos);
            Assert::IsTrue(updated1.find("\"File Explorer\": false") != std::string::npos);
            Assert::IsTrue(updated1.find("\"id\": 7") != std::string::npos);

            const std::string updated2 = ToggleModuleInJson(updated1, L"File Explorer", true);
            auto slots = BuildDefaultGridSlots();
            ApplyEnabledStatesFromJson(slots, updated2);
            Assert::IsTrue(slots[0].enabled);  // AlwaysOnTop unchanged
            Assert::IsFalse(slots[2].enabled); // Shortcut Guide stayed false
            Assert::IsTrue(slots[5].enabled);  // File Explorer flipped true
        }

        TEST_METHOD(ToggleModuleRecoversFromEmptyMalformedAndNonObjectEnabled)
        {
            const std::string fromEmpty = ToggleModuleInJson("", L"Awake", false);
            Assert::IsFalse(HasUtf8Bom(fromEmpty));
            Assert::AreEqual('\n', fromEmpty.back());
            auto slots = BuildDefaultGridSlots();
            ApplyEnabledStatesFromJson(slots, fromEmpty);
            Assert::IsFalse(slots[3].enabled);
            Assert::IsTrue(slots[0].enabled);

            const std::string fromMalformed = ToggleModuleInJson("{not-json", L"ColorPicker", false);
            slots = BuildDefaultGridSlots();
            ApplyEnabledStatesFromJson(slots, fromMalformed);
            Assert::IsFalse(slots[4].enabled);

            const std::string fromNonObjectRoot = ToggleModuleInJson("[1,2,3]", L"PowerDisplay", false);
            slots = BuildDefaultGridSlots();
            ApplyEnabledStatesFromJson(slots, fromNonObjectRoot);
            Assert::IsFalse(slots[6].enabled);

            const std::string fromBadEnabled = ToggleModuleInJson("{\"keep\":1,\"enabled\":true}", L"GrabAndMove", false);
            Assert::IsTrue(fromBadEnabled.find("\"keep\": 1") != std::string::npos);
            slots = BuildDefaultGridSlots();
            ApplyEnabledStatesFromJson(slots, fromBadEnabled);
            Assert::IsFalse(slots[1].enabled);
        }

        TEST_METHOD(WriteAndReadFileUtf8AtomicRoundTripAndCleansTmp)
        {
            ScopedTempDir tempDir(L"PowerToysSettingsUITest");
            const std::filesystem::path nestedPath = tempDir.path / L"sub" / L"settings.json";
            const std::wstring targetPath = nestedPath.wstring();
            const std::wstring tmpPath = targetPath + L".tmp";

            const std::string content1 = ToggleModuleInJson(
                "{\"note\":\"안녕하세요 🚀 \\\"quoted\\\"\"}",
                L"Shortcut Guide",
                false);

            Assert::IsTrue(WriteFileUtf8Atomic(targetPath, content1));
            Assert::IsTrue(std::filesystem::exists(nestedPath));
            Assert::IsFalse(std::filesystem::exists(tmpPath));

            std::string readBack1;
            Assert::IsTrue(ReadFileUtf8(targetPath, readBack1));
            Assert::AreEqual(content1, readBack1);

            const std::string content2 = ToggleModuleInJson(readBack1, L"Shortcut Guide", true);
            Assert::IsTrue(WriteFileUtf8Atomic(targetPath, content2));
            Assert::IsFalse(std::filesystem::exists(tmpPath));

            std::string readBack2;
            Assert::IsTrue(ReadFileUtf8(targetPath, readBack2));
            Assert::AreEqual(content2, readBack2);

            std::string missingOut = "stale";
            Assert::IsFalse(ReadFileUtf8((tempDir.path / L"does_not_exist.json").wstring(), missingOut));
            Assert::IsTrue(missingOut.empty());
        }

        TEST_METHOD(RefreshBuiltStatusDetectsPresentDlls)
        {
            ScopedTempDir tempDir(L"PowerToysSettingsUIBuilt");
            Assert::IsTrue(WriteFileUtf8Atomic((tempDir.path / L"PowerToys.AwakeModuleInterface.dll").wstring(), "stub"));
            Assert::IsTrue(WriteFileUtf8Atomic((tempDir.path / L"PowerToys.ColorPicker.dll").wstring(), "stub"));
            Assert::IsTrue(WriteFileUtf8Atomic((tempDir.path / L"PowerToys.ShortcutGuideModuleInterface.dll").wstring(), "stub"));

            auto slots = BuildDefaultGridSlots();
            RefreshBuiltStatus(slots, tempDir.path.wstring());

            Assert::IsFalse(slots[0].built);
            Assert::IsFalse(slots[1].built);
            Assert::IsTrue(slots[2].built);
            Assert::IsTrue(slots[3].built);
            Assert::IsTrue(slots[4].built);
            Assert::IsFalse(slots[5].built);
            Assert::IsFalse(slots[6].built);
            Assert::IsFalse(slots[7].built);
            Assert::IsFalse(slots[8].built);
            Assert::IsFalse(slots[9].built);
            Assert::AreEqual(3, CountBuiltModules(slots));
        }

        TEST_METHOD(BomInputIsParsedAndWrittenWithoutBom)
        {
            const std::string withBom = "\xEF\xBB\xBF{\"enabled\":{\"AlwaysOnTop\":false}}";
            auto slots = BuildDefaultGridSlots();
            ApplyEnabledStatesFromJson(slots, withBom);
            Assert::IsFalse(slots[0].enabled);

            const std::string updated = ToggleModuleInJson(withBom, L"Awake", false);
            Assert::IsFalse(HasUtf8Bom(updated));
            slots = BuildDefaultGridSlots();
            ApplyEnabledStatesFromJson(slots, updated);
            Assert::IsFalse(slots[0].enabled);
            Assert::IsFalse(slots[3].enabled);
        }
    };
}
