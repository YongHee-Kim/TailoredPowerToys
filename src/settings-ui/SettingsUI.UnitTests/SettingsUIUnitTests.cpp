#include "pch.h"

#include "GridLayout.h"
#include "Hotkey.h"
#include "JsonDoc.h"
#include "Localization.h"
#include "ModuleCatalog.h"
#include "PanelLayout.h"
#include "SettingsModel.h"
#include "UpdaterModel.h"

#include <set>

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

    const ShortcutRowDescriptor& RequireRow(std::wstring_view moduleKey, std::wstring_view propertyKey)
    {
        const ShortcutRowDescriptor* found = nullptr;
        for (const auto& row : GetShortcutRows())
        {
            if (row.moduleKey == moduleKey && row.propertyKey == propertyKey)
            {
                found = &row;
                break;
            }
        }
        if (found == nullptr)
        {
            Assert::Fail(L"Shortcut row not found in catalog.");
        }
        return *found;
    }
}

namespace SettingsUIUnitTests
{
    TEST_CLASS(ModuleCatalogTests)
    {
    public:
        TEST_METHOD(CatalogContainsExact14UniqueModulesAndDefaults)
        {
            const auto catalog = GetModuleCatalog();
            Assert::AreEqual(static_cast<size_t>(kModuleCount), catalog.size());
            Assert::AreEqual(static_cast<size_t>(14), catalog.size());

            struct ExpectedModule
            {
                const wchar_t* settingsKey;
                const wchar_t* displayName;
                const wchar_t* dllFileName;
                const wchar_t* iconId;
                int atlasIndex;
                bool defaultEnabled;
            };

            constexpr std::array<ExpectedModule, 14> expected = { {
                { L"AlwaysOnTop", L"Always On Top", L"PowerToys.AlwaysOnTopModuleInterface.dll", L"always_on_top", 0, true },
                { L"GrabAndMove", L"Grab And Move", L"PowerToys.GrabAndMoveModuleInterface.dll", L"grab_and_move", 1, true },
                { L"Shortcut Guide", L"Shortcut Guide", L"PowerToys.ShortcutGuideModuleInterface.dll", L"shortcut_guide", 2, true },
                { L"Awake", L"Awake", L"PowerToys.AwakeModuleInterface.dll", L"awake", 3, true },
                { L"ColorPicker", L"Color Picker", L"PowerToys.ColorPicker.dll", L"color_picker", 4, true },
                { L"File Explorer", L"File Explorer Add-ons", L"PowerToys.powerpreview.dll", L"file_explorer", 5, true },
                { L"PowerDisplay", L"Power Display", L"PowerToys.PowerDisplayModuleInterface.dll", L"power_display", 6, true },
                { L"MouseWithoutBorders", L"Mouse Without Borders", L"PowerToys.MouseWithoutBordersModuleInterface.dll", L"mouse_without_borders", 7, false },
                { L"ZoomIt", L"ZoomIt", L"PowerToys.ZoomItModuleInterface.dll", L"zoomit", 8, false },
                { L"AltWindowCycle", L"Window Hopper", L"PowerToys.AltWindowCycle.dll", L"window_hopper", 9, false },
                { L"Peek", L"Peek", L"PowerToys.Peek.dll", L"peek", 10, true },
                { L"PowerRename", L"PowerRename", L"PowerToys.PowerRenameExt.dll", L"powerrename", 11, true },
                { L"Image Resizer", L"Image Resizer", L"PowerToys.ImageResizerExt.dll", L"image_resizer", 12, true },
                { L"DisplayToggle", L"Display Toggle", L"PowerToys.DisplayToggleModuleInterface.dll", L"display_toggle", 26, true }
            } };

            std::set<std::wstring_view> keys;
            std::set<std::wstring_view> dlls;
            std::set<std::wstring_view> icons;
            std::set<int> atlasIndices;

            for (size_t i = 0; i < expected.size(); ++i)
            {
                const auto& mod = catalog[i];
                Assert::AreEqual(expected[i].settingsKey, std::wstring(mod.settingsKey).c_str());
                Assert::AreEqual(expected[i].displayName, std::wstring(mod.displayName).c_str());
                Assert::AreEqual(expected[i].dllFileName, std::wstring(mod.dllFileName).c_str());
                Assert::AreEqual(expected[i].iconId, std::wstring(mod.iconId).c_str());
                Assert::AreEqual(expected[i].atlasIndex, mod.atlasIndex);
                Assert::AreEqual(expected[i].defaultEnabled, mod.defaultEnabled);
                Assert::IsFalse(mod.description.empty());

                Assert::IsTrue(keys.insert(mod.settingsKey).second);
                Assert::IsTrue(dlls.insert(mod.dllFileName).second);
                Assert::IsTrue(icons.insert(mod.iconId).second);
                Assert::IsTrue(atlasIndices.insert(mod.atlasIndex).second);

                Assert::AreEqual(static_cast<int>(i), FindDefaultSlotIndex(mod.settingsKey));
                const auto* found = FindModuleDescriptor(mod.settingsKey);
                Assert::IsNotNull(found);
                Assert::AreEqual(mod.atlasIndex, found->atlasIndex);
            }

            Assert::IsNull(FindModuleDescriptor(L"NoSuchModule"));
            Assert::AreEqual(-1, FindDefaultSlotIndex(L"NoSuchModule"));

            const auto* colorPicker = FindModuleDescriptor(L"ColorPicker");
            Assert::IsNotNull(colorPicker);
            Assert::AreEqual(25, colorPicker->accent.atlasIndex);
            Assert::AreEqual(0x005CE6U, colorPicker->accent.colorOnRgb);
            Assert::AreEqual(0x38B6FFU, colorPicker->accent.colorOffRgb);
        }

        TEST_METHOD(ShortcutLedgerHasExact34ValidConflictFreeRows)
        {
            const auto rows = GetShortcutRows();
            Assert::AreEqual(static_cast<size_t>(34), rows.size());

            std::vector<HotkeyBindingEntry> entries;
            for (size_t i = 0; i < rows.size(); ++i)
            {
                const auto& row = rows[i];
                Assert::IsNotNull(FindModuleDescriptor(row.moduleKey));
                Assert::IsFalse(row.propertyKey.empty());
                Assert::IsFalse(row.actionLabel.empty());

                if (row.kind == ShortcutRowKind::Chord)
                {
                    Assert::IsTrue(IsValidBinding(row.defaultChord));
                    entries.push_back(HotkeyBindingEntry{
                        i,
                        std::wstring(row.moduleKey),
                        std::wstring(FindModuleDescriptor(row.moduleKey)->displayName),
                        std::wstring(row.actionLabel),
                        row.defaultChord
                    });
                }
                else if (row.kind == ShortcutRowKind::Enum)
                {
                    Assert::IsTrue(row.enumOptions.size() >= 2U);
                    bool foundDefault = false;
                    for (const auto& opt : row.enumOptions)
                    {
                        if (opt.value == row.defaultIntValue)
                        {
                            foundDefault = true;
                        }
                    }
                    Assert::IsTrue(foundDefault);
                }
            }

            const auto conflicts = FindInternalConflicts(entries);
            Assert::IsTrue(conflicts.empty());

            // Verify per-module row counts and wrappedInValue flags.
            Assert::AreEqual(static_cast<size_t>(3), GetShortcutRowIndicesForModule(L"AlwaysOnTop").size());
            Assert::AreEqual(static_cast<size_t>(2), GetShortcutRowIndicesForModule(L"GrabAndMove").size());
            Assert::AreEqual(static_cast<size_t>(2), GetShortcutRowIndicesForModule(L"Shortcut Guide").size());
            Assert::AreEqual(static_cast<size_t>(0), GetShortcutRowIndicesForModule(L"Awake").size());
            Assert::AreEqual(static_cast<size_t>(1), GetShortcutRowIndicesForModule(L"ColorPicker").size());
            Assert::AreEqual(static_cast<size_t>(0), GetShortcutRowIndicesForModule(L"File Explorer").size());
            Assert::AreEqual(static_cast<size_t>(1), GetShortcutRowIndicesForModule(L"PowerDisplay").size());
            Assert::AreEqual(static_cast<size_t>(10), GetShortcutRowIndicesForModule(L"MouseWithoutBorders").size());
            Assert::AreEqual(static_cast<size_t>(1), GetShortcutRowIndicesForModule(L"DisplayToggle").size());
            Assert::AreEqual(static_cast<size_t>(11), GetShortcutRowIndicesForModule(L"ZoomIt").size());
            Assert::AreEqual(static_cast<size_t>(2), GetShortcutRowIndicesForModule(L"AltWindowCycle").size());
            Assert::AreEqual(static_cast<size_t>(1), GetShortcutRowIndicesForModule(L"Peek").size());
            Assert::AreEqual(static_cast<size_t>(0), GetShortcutRowIndicesForModule(L"PowerRename").size());
            Assert::AreEqual(static_cast<size_t>(0), GetShortcutRowIndicesForModule(L"Image Resizer").size());

            for (const auto& row : rows)
            {
                if (row.moduleKey == L"AlwaysOnTop" || row.moduleKey == L"GrabAndMove" || row.moduleKey == L"ZoomIt")
                {
                    Assert::IsTrue(row.wrappedInValue);
                }
                else if (row.moduleKey == L"Shortcut Guide")
                {
                    const bool expectedWrapped = (row.propertyKey == L"use_legacy_press_win_key_behavior");
                    Assert::AreEqual(expectedWrapped, row.wrappedInValue);
                }
                else if (row.moduleKey == L"MouseWithoutBorders")
                {
                    const bool expectedWrapped = (row.propertyKey == L"EasyMouse");
                    Assert::AreEqual(expectedWrapped, row.wrappedInValue);
                }
                else
                {
                    Assert::IsFalse(row.wrappedInValue);
                }
            }

            const auto& easyMouseRow = RequireRow(L"MouseWithoutBorders", L"EasyMouse");
            Assert::IsTrue(easyMouseRow.kind == ShortcutRowKind::Enum);
            Assert::AreEqual(1, easyMouseRow.defaultIntValue);
            Assert::AreEqual(static_cast<size_t>(4), easyMouseRow.enumOptions.size());
            Assert::AreEqual(std::string("Ctrl + Alt + F1"), ToDisplayString(RequireRow(L"MouseWithoutBorders", L"SwitchToMachine1Shortcut").defaultChord));
            Assert::AreEqual(std::string("Ctrl + Alt + F2"), ToDisplayString(RequireRow(L"MouseWithoutBorders", L"SwitchToMachine2Shortcut").defaultChord));
            Assert::AreEqual(std::string("Ctrl + Alt + F3"), ToDisplayString(RequireRow(L"MouseWithoutBorders", L"SwitchToMachine3Shortcut").defaultChord));
            Assert::AreEqual(std::string("Ctrl + Alt + F4"), ToDisplayString(RequireRow(L"MouseWithoutBorders", L"SwitchToMachine4Shortcut").defaultChord));
            Assert::IsTrue(IsUnassigned(RequireRow(L"MouseWithoutBorders", L"CycleMachineShortcut").defaultChord));
            Assert::IsFalse(RequireRow(L"MouseWithoutBorders", L"CycleMachineShortcut").wrappedInValue);
            Assert::IsTrue(IsUnassigned(RequireRow(L"MouseWithoutBorders", L"Switch2AllPCShortcut").defaultChord));
            Assert::AreEqual(std::string("Win + Ctrl + T"), ToDisplayString(RequireRow(L"AlwaysOnTop", L"hotkey").defaultChord));
            Assert::AreEqual(std::string("Win + Ctrl + ="), ToDisplayString(RequireRow(L"AlwaysOnTop", L"increase-opacity-hotkey").defaultChord));
            Assert::AreEqual(std::string("Win + Ctrl + -"), ToDisplayString(RequireRow(L"AlwaysOnTop", L"decrease-opacity-hotkey").defaultChord));
            Assert::AreEqual(std::string("Win + Shift + /"), ToDisplayString(RequireRow(L"Shortcut Guide", L"open_shortcutguide").defaultChord));
            Assert::AreEqual(std::string("Alt + `"), ToDisplayString(RequireRow(L"AltWindowCycle", L"next_window_shortcut").defaultChord));
            Assert::AreEqual(std::string("Alt + Shift + `"), ToDisplayString(RequireRow(L"AltWindowCycle", L"previous_window_shortcut").defaultChord));
            Assert::AreEqual(std::string("Ctrl + Space"), ToDisplayString(RequireRow(L"Peek", L"ActivationShortcut").defaultChord));
        }
    };

    TEST_CLASS(GridLayoutTests)
    {
    public:
        TEST_METHOD(DefaultOrderHas14OccupiedAnd2EmptySlots)
        {
            const GridSlots grid = BuildDefaultGridOrder();
            Assert::AreEqual(static_cast<size_t>(16), grid.size());
            const auto catalog = GetModuleCatalog();
            for (size_t i = 0; i < 14; ++i)
            {
                Assert::AreEqual(std::wstring(catalog[i].settingsKey), grid[i]);
            }
            Assert::IsTrue(grid[14].empty());
            Assert::IsTrue(grid[15].empty());
        }

        TEST_METHOD(MoveGridSlotShiftsTheModulesInBetween)
        {
            GridSlots grid = BuildDefaultGridOrder();
            const GridSlots original = grid;
            Assert::IsFalse(MoveGridSlot(grid, -1, 0));
            Assert::IsFalse(MoveGridSlot(grid, 0, 16));
            Assert::IsFalse(MoveGridSlot(grid, 3, 3));
            Assert::IsTrue(grid == original);

            // Down: 0 goes to 2, and 1 and 2 move up.
            Assert::IsTrue(MoveGridSlot(grid, 0, 2));
            Assert::AreEqual(original[1], grid[0]);
            Assert::AreEqual(original[2], grid[1]);
            Assert::AreEqual(original[0], grid[2]);
            Assert::AreEqual(original[3], grid[3]);

            // Up again restores the order.
            Assert::IsTrue(MoveGridSlot(grid, 2, 0));
            Assert::IsTrue(grid == original);
        }

        TEST_METHOD(NormalizeGridDropsUnknownDeduplicatesAndAppendsMissing)
        {
            GridSlots grid{};
            grid[0] = L"UnknownMod";
            grid[1] = L"Peek";
            grid[2] = L"Awake";
            grid[3] = L"Peek"; // Duplicate -> dropped, keeping index 1.
            grid[4] = L"DisplayToggle";
            grid[5] = L"AlsoUnknown";

            NormalizeGrid(grid);

            Assert::AreEqual(L"AlwaysOnTop", grid[0].c_str());
            Assert::AreEqual(L"Peek", grid[1].c_str());
            Assert::AreEqual(L"Awake", grid[2].c_str());
            Assert::AreEqual(L"GrabAndMove", grid[3].c_str());
            Assert::AreEqual(L"DisplayToggle", grid[4].c_str());

            std::set<std::wstring> present;
            for (const auto& key : grid)
            {
                if (!key.empty())
                {
                    Assert::IsTrue(present.insert(key).second);
                    Assert::IsNotNull(FindModuleDescriptor(key));
                }
            }
            Assert::AreEqual(static_cast<size_t>(14), present.size());
        }

        TEST_METHOD(UiStateRoundTripClampsAndNormalizesShortOrLongArrays)
        {
            UiState input{};
            input.grid = BuildDefaultGridOrder();
            std::swap(input.grid[0], input.grid[14]);
            input.bootSplash = true;
            input.sound = false;
            input.volume = 140;           // Clamped to 100

            const std::string serialized = SerializeUiStateJson(input);
            Assert::IsFalse(HasUtf8Bom(serialized));
            Assert::IsTrue(serialized.find("\"version\": 1") != std::string::npos);
            Assert::IsTrue(serialized.find("\"palette\": \"overseer\"") != std::string::npos);
            Assert::IsTrue(serialized.find("\"scanlines\": false") != std::string::npos);

            const UiState roundTripped = ParseUiStateJson(serialized);
            Assert::AreEqual(L"AlwaysOnTop", roundTripped.grid[14].c_str());
            Assert::IsTrue(roundTripped.grid[0].empty());
            Assert::IsTrue(roundTripped.bootSplash);
            Assert::IsFalse(roundTripped.sound);
            Assert::AreEqual(100, roundTripped.volume);

            // Short array with non-string item, negative volume, and a field from an older version.
            const UiState fromShort = ParseUiStateJson(R"({"grid":["ZoomIt", 42, "Bogus"],"volume":-5,"leftPanelWidth":900.5})");
            Assert::AreEqual(L"ZoomIt", fromShort.grid[0].c_str());
            Assert::AreEqual(0, fromShort.volume);
            Assert::AreEqual(false, fromShort.bootSplash);
            Assert::AreEqual(true, fromShort.sound);

            // Long array (> 16 items) still normalizes cleanly to 16 slots with all 14 modules.
            const UiState fromLong = ParseUiStateJson(R"({
                "grid": ["Peek","Awake","Unknown","1","2","3","4","5","6","7","8","9","10","11","12","13","14","ColorPicker"]
            })");
            Assert::AreEqual(L"Peek", fromLong.grid[0].c_str());
            Assert::AreEqual(L"Awake", fromLong.grid[1].c_str());
            std::set<std::wstring> unique;
            for (const auto& k : fromLong.grid)
            {
                if (!k.empty())
                {
                    Assert::IsTrue(unique.insert(k).second);
                }
            }
            Assert::AreEqual(static_cast<size_t>(14), unique.size());

            // Malformed JSON yields defaults.
            const UiState fromBad = ParseUiStateJson("{bad");
            Assert::AreEqual(L"AlwaysOnTop", fromBad.grid[0].c_str());
            Assert::AreEqual(50, fromBad.volume);
        }
    };

    TEST_CLASS(PanelLayoutTests)
    {
        static std::vector<Panel::FlowItem> Sections(std::initializer_list<int> rowCounts)
        {
            std::vector<Panel::FlowItem> items;
            for (const int rows : rowCounts)
            {
                items.push_back({ .height = 30.0f, .gapBefore = 18.0f, .heading = true });
                items.insert(items.end(), static_cast<size_t>(rows), { .height = 30.0f });
            }
            return items;
        }

    public:
        TEST_METHOD(ColumnCountFollowsTheWidth)
        {
            Assert::AreEqual(1, Panel::CountColumns(100.0f, 290.0f, 28.0f));
            Assert::AreEqual(1, Panel::CountColumns(607.0f, 290.0f, 28.0f));
            Assert::AreEqual(2, Panel::CountColumns(608.0f, 290.0f, 28.0f));
            Assert::AreEqual(3, Panel::CountColumns(926.0f, 290.0f, 28.0f));
            Assert::AreEqual(3, Panel::CountColumns(5000.0f, 290.0f, 28.0f));
        }

        TEST_METHOD(ColumnsKeepOrderAndNeverEndWithAHeading)
        {
            const auto items = Sections({ 3, 2, 2, 1, 10, 1, 11, 2, 1 });
            for (int columns = 1; columns <= 3; ++columns)
            {
                const Panel::Flow flow = Panel::FlowColumns(items, columns);
                size_t next = 0;
                for (size_t i = 0; i < flow.placements.size(); ++i)
                {
                    const Panel::FlowPlacement& placed = flow.placements[i];
                    Assert::IsTrue(placed.column < columns);
                    const bool lastInColumn = i + 1 == flow.placements.size() || flow.placements[i + 1].column != placed.column;
                    Assert::IsFalse(items[placed.item].heading && lastInColumn);
                    const bool firstInColumn = i == 0 || flow.placements[i - 1].column != placed.column;
                    Assert::IsTrue(!firstInColumn || items[placed.item].heading);
                    // A heading can come back at the top of a column. Everything else appears once, in order.
                    if (placed.item == next)
                    {
                        ++next;
                    }
                    else
                    {
                        Assert::IsTrue(firstInColumn && items[placed.item].heading && placed.item < next);
                    }
                }
                Assert::AreEqual(items.size(), next);
            }
        }

        TEST_METHOD(ColumnsAreBalanced)
        {
            const Panel::Flow flow = Panel::FlowColumns(Sections({ 4, 4, 4 }), 3);
            Assert::AreEqual(150.0f, flow.height);
            Assert::AreEqual(static_cast<size_t>(15), flow.placements.size());
            Assert::AreEqual(0.0f, Panel::FlowColumns({}, 3).height);
        }
    };

    TEST_CLASS(HotkeyTests)
    {
    public:
        TEST_METHOD(ValidationRulesCoverModifiersSingleKeysFunctionKeysAndUnassigned)
        {
            Assert::IsTrue(IsModifierVk(0x10U)); // VK_SHIFT
            Assert::IsTrue(IsModifierVk(0x11U)); // VK_CONTROL
            Assert::IsTrue(IsModifierVk(0x12U)); // VK_MENU
            Assert::IsTrue(IsModifierVk(0x5BU)); // VK_LWIN
            Assert::IsTrue(IsModifierVk(0x5CU)); // VK_RWIN
            Assert::IsTrue(IsModifierVk(0xA0U)); // VK_LSHIFT
            Assert::IsTrue(IsModifierVk(0xA5U)); // VK_RMENU
            Assert::IsFalse(IsModifierVk(static_cast<uint32_t>('T')));

            Assert::IsTrue(IsFunctionKeyAllowedAlone(0x7CU)); // F13
            Assert::IsTrue(IsFunctionKeyAllowedAlone(0x87U)); // F24
            Assert::IsFalse(IsFunctionKeyAllowedAlone(0x7BU)); // F12

            // Unassigned valid.
            Assert::IsTrue(IsValidBinding(HotkeyChord{}));
            // Bare modifier invalid.
            Assert::IsFalse(IsValidBinding(HotkeyChord{ false, true, false, false, 0x11U }));
            Assert::IsFalse(IsValidBinding(HotkeyChord{ false, false, false, false, 0x10U }));
            // Single letter / F12 invalid.
            Assert::IsFalse(IsValidBinding(HotkeyChord{ false, false, false, false, static_cast<uint32_t>('A') }));
            Assert::IsFalse(IsValidBinding(HotkeyChord{ false, false, false, false, 0x7BU }));
            // Win+T valid.
            Assert::IsTrue(IsValidBinding(HotkeyChord{ true, false, false, false, static_cast<uint32_t>('T') }));
            // F13 alone valid.
            Assert::IsTrue(IsValidBinding(HotkeyChord{ false, false, false, false, 0x7CU }));
            // Out-of-range VK invalid.
            Assert::IsFalse(IsValidBinding(HotkeyChord{ true, false, false, false, 256U }));
        }

        TEST_METHOD(KeyLabelsAreReadable)
        {
            Assert::AreEqual(std::string("Ctrl + Alt + Num 0"), ToDisplayString(HotkeyChord{ .ctrl = true, .alt = true, .code = 0x60U }));
            Assert::AreEqual(std::string("Num 9"), VkCodeToKeyLabel(0x69U));
            Assert::AreEqual(std::string("Num /"), VkCodeToKeyLabel(0x6FU));
            Assert::AreEqual(std::string("Print Screen"), VkCodeToKeyLabel(0x2CU));
            Assert::AreEqual(std::string("Volume Up"), VkCodeToKeyLabel(0xAFU));
            // The name in the settings files doesn't change.
            Assert::AreEqual(std::string("0x60"), VkCodeToKeyName(0x60U));
        }

        TEST_METHOD(KeyNamesChipsAndDisplayStringsMatchSpec)
        {
            Assert::AreEqual(std::string("T"), VkCodeToKeyName(static_cast<uint32_t>('T')));
            Assert::AreEqual(std::string("9"), VkCodeToKeyName(static_cast<uint32_t>('9')));
            Assert::AreEqual(std::string("F1"), VkCodeToKeyName(0x70U));
            Assert::AreEqual(std::string("F24"), VkCodeToKeyName(0x87U));
            Assert::AreEqual(std::string("SPACE"), VkCodeToKeyName(0x20U));
            Assert::AreEqual(std::string("Space"), VkCodeToKeyLabel(0x20U));
            Assert::AreEqual(std::string("PGUP"), VkCodeToKeyName(0x21U));
            Assert::AreEqual(std::string("Page Up"), VkCodeToKeyLabel(0x21U));
            Assert::AreEqual(std::string("F1"), VkCodeToKeyLabel(0x70U));
            Assert::AreEqual(std::string("PGDN"), VkCodeToKeyName(0x22U));
            Assert::AreEqual(std::string(";"), VkCodeToKeyName(0xBAU));
            Assert::AreEqual(std::string("="), VkCodeToKeyName(0xBBU));
            Assert::AreEqual(std::string(","), VkCodeToKeyName(0xBCU));
            Assert::AreEqual(std::string("-"), VkCodeToKeyName(0xBDU));
            Assert::AreEqual(std::string("."), VkCodeToKeyName(0xBEU));
            Assert::AreEqual(std::string("/"), VkCodeToKeyName(0xBFU));
            Assert::AreEqual(std::string("`"), VkCodeToKeyName(0xC0U));
            Assert::AreEqual(std::string("["), VkCodeToKeyName(0xDBU));
            Assert::AreEqual(std::string("\\"), VkCodeToKeyName(0xDCU));
            Assert::AreEqual(std::string("]"), VkCodeToKeyName(0xDDU));
            Assert::AreEqual(std::string("'"), VkCodeToKeyName(0xDEU));
            Assert::AreEqual(std::string("0x05"), VkCodeToKeyName(0x05U));
            Assert::AreEqual(std::string("0xAF"), VkCodeToKeyName(0xAFU));

            const HotkeyChord chord{ true, true, false, false, static_cast<uint32_t>('T') };
            const auto chips = ToChips(chord);
            Assert::AreEqual(static_cast<size_t>(3), chips.size());
            Assert::AreEqual(std::string("Win"), chips[0]);
            Assert::AreEqual(std::string("Ctrl"), chips[1]);
            Assert::AreEqual(std::string("T"), chips[2]);
            Assert::AreEqual(std::string("Win + Ctrl + T"), ToDisplayString(chord));

            Assert::IsTrue(ToChips(HotkeyChord{}).empty());
            Assert::IsTrue(ToDisplayString(HotkeyChord{}).empty());
        }

        TEST_METHOD(JsonRoundTripSupportsBareWrappedAndRejectsInvalid)
        {
            const HotkeyChord chord{ true, false, true, true, 0xC0U };

            const JsonValue bare = SerializeHotkeyToJson(chord, false);
            Assert::IsNull(bare.FindObjectField("value"));
            std::string keyName;
            Assert::IsTrue(bare.FindObjectField("key")->TryGetString(keyName));
            Assert::AreEqual(std::string("`"), keyName);
            HotkeyChord parsedBare{};
            Assert::IsTrue(TryParseHotkeyFromJson(bare, parsedBare));
            Assert::IsTrue(chord == parsedBare);

            const JsonValue wrapped = SerializeHotkeyToJson(chord, true);
            Assert::IsNotNull(wrapped.FindObjectField("value"));
            HotkeyChord parsedWrapped{};
            Assert::IsTrue(TryParseHotkeyFromJson(wrapped, parsedWrapped));
            Assert::IsTrue(chord == parsedWrapped);

            const JsonValue unassignedJson = SerializeHotkeyToJson(HotkeyChord{}, false);
            Assert::IsTrue(unassignedJson.FindObjectField("key")->TryGetString(keyName));
            Assert::IsTrue(keyName.empty());
            HotkeyChord parsedUnassigned{ true, true, true, true, 65U };
            Assert::IsTrue(TryParseHotkeyFromJson(unassignedJson, parsedUnassigned));
            Assert::IsTrue(IsUnassigned(parsedUnassigned));

            JsonValue badNode;
            Assert::IsTrue(ParseJsonDocument(R"({"code":256})", badNode));
            Assert::IsFalse(TryParseHotkeyFromJson(badNode, parsedBare));
            Assert::IsTrue(ParseJsonDocument(R"({"code":-1})", badNode));
            Assert::IsFalse(TryParseHotkeyFromJson(badNode, parsedBare));
            Assert::IsTrue(ParseJsonDocument(R"({"win":"yes","code":65})", badNode));
            Assert::IsFalse(TryParseHotkeyFromJson(badNode, parsedBare));
            Assert::IsTrue(ParseJsonDocument(R"({"value":123})", badNode));
            Assert::IsFalse(TryParseHotkeyFromJson(badNode, parsedBare));
            Assert::IsTrue(ParseJsonDocument(R"({})", badNode));
            Assert::IsFalse(TryParseHotkeyFromJson(badNode, parsedBare));
        }

        TEST_METHOD(FindInternalConflictsDetectsClashesAndIgnoresUnassignedAndSelf)
        {
            const HotkeyChord clash{ true, true, false, false, static_cast<uint32_t>('K') };
            const HotkeyChord unique{ false, true, false, true, static_cast<uint32_t>('M') };
            const std::array<HotkeyBindingEntry, 5> entries = { {
                { 10, L"A", L"ModA", L"Act1", clash },
                { 11, L"B", L"ModB", L"Act2", HotkeyChord{} },
                { 12, L"C", L"ModC", L"Act3", clash },
                { 13, L"D", L"ModD", L"Act4", unique },
                { 14, L"E", L"ModE", L"Act5", HotkeyChord{} }
            } };

            const auto conflicts = FindInternalConflicts(entries);
            Assert::AreEqual(static_cast<size_t>(2), conflicts.size());
            Assert::AreEqual(static_cast<size_t>(10), conflicts[0].rowIndex);
            Assert::AreEqual(static_cast<size_t>(1), conflicts[0].conflictingRowIndices.size());
            Assert::AreEqual(static_cast<size_t>(12), conflicts[0].conflictingRowIndices[0]);
            Assert::AreEqual(static_cast<size_t>(12), conflicts[1].rowIndex);
            Assert::AreEqual(static_cast<size_t>(1), conflicts[1].conflictingRowIndices.size());
            Assert::AreEqual(static_cast<size_t>(10), conflicts[1].conflictingRowIndices[0]);
        }
    };

    TEST_CLASS(JsonDocAndModuleSettingsTests)
    {
    public:
        TEST_METHOD(JsonDocPathHelpersAndStrictRejections)
        {
            JsonValue root = JsonValue::MakeObject();
            root.SetAtPath({ "a", "b", "c" }, JsonValue::MakeInt(42));
            root.SetAtPath({ "a", "d" }, JsonValue::MakeDouble(3.25));
            root.SetAtPath({ "a", "flag" }, JsonValue::MakeBool(true));

            int64_t intVal = 0;
            Assert::IsNotNull(root.FindAtPath({ "a", "b", "c" }));
            Assert::IsTrue(root.FindAtPath({ "a", "b", "c" })->TryGetInt64(intVal));
            Assert::AreEqual<int64_t>(42, intVal);

            double dblVal = 0.0;
            Assert::IsTrue(root.FindAtPath({ "a", "d" })->TryGetDouble(dblVal));
            Assert::AreEqual(3.25, dblVal);

            bool boolVal = false;
            Assert::IsTrue(root.FindAtPath({ "a", "flag" })->TryGetBool(boolVal));
            Assert::IsTrue(boolVal);
            Assert::IsNull(root.FindAtPath({ "a", "missing", "leaf" }));

            // Non-finite double falls back to valid JSON "0".
            const JsonValue nanNum = JsonValue::MakeDouble(std::numeric_limits<double>::quiet_NaN());
            Assert::AreEqual(std::string("0"), nanNum.rawNumber);

            // Strict RFC-8259 rejections.
            JsonValue out;
            Assert::IsFalse(ParseJsonDocument(R"({"a":1,})", out));
            Assert::IsFalse(ParseJsonDocument(R"({"a":01})", out));
            Assert::IsFalse(ParseJsonDocument(R"({"a":"\uD800"})", out));
            Assert::IsFalse(ParseJsonDocument("{\"a\":\"\x01\"}", out));

            // Max depth 128 rejected.
            std::string deep(130, '[');
            deep.append(130, ']');
            Assert::IsFalse(ParseJsonDocument(deep, out));

            // UTF-8 / UTF-16 round-trip.
            const std::wstring original = L"PowerToys \uD55C\uAE00 \x2014 OK";
            Assert::AreEqual(original, Utf8ToWide(WideToUtf8(original)));
        }

        TEST_METHOD(ModuleHotkeyIntBoolReadWritePreservesUnknownKeysAndShape)
        {
            const auto& aotRow = RequireRow(L"AlwaysOnTop", L"hotkey");           // wrapped=true
            const auto& peekRow = RequireRow(L"Peek", L"ActivationShortcut");     // wrapped=false
            const auto& gmRow = RequireRow(L"GrabAndMove", L"modifierKey");       // Enum, wrapped=true
            const auto& sgBoolRow = RequireRow(L"Shortcut Guide", L"use_legacy_press_win_key_behavior"); // Bool, wrapped=true

            // Missing/malformed creates skeleton with name/version/properties.
            const HotkeyChord customChord{ true, false, true, false, static_cast<uint32_t>('J') };
            const std::string createdWrapped = WriteModuleHotkeyInJson("{broken", L"AlwaysOnTop", aotRow, customChord);
            JsonValue parsed;
            Assert::IsTrue(ParseJsonDocument(createdWrapped, parsed));
            std::string name;
            std::string version;
            Assert::IsTrue(parsed.FindObjectField("name")->TryGetString(name));
            Assert::IsTrue(parsed.FindObjectField("version")->TryGetString(version));
            Assert::AreEqual(std::string("AlwaysOnTop"), name);
            Assert::AreEqual(std::string("1.0"), version);
            Assert::IsNotNull(parsed.FindAtPath({ "properties", "hotkey", "value" }));
            Assert::IsTrue(customChord == ReadModuleHotkey(createdWrapped, aotRow));

            // Bare write preserves unknown keys and unrelated properties.
            constexpr std::string_view existingPeek = R"({
  "name": "Peek",
  "version": "1.0",
  "customTop": 99,
  "properties": {
    "OtherProp": { "value": "keep-me" },
    "ActivationShortcut": { "win": false, "ctrl": true, "alt": false, "shift": false, "code": 32 }
  }
})";
            const HotkeyChord newPeek{ false, true, false, true, 0x20U };
            const std::string updatedPeek = WriteModuleHotkeyInJson(existingPeek, L"Peek", peekRow, newPeek);
            Assert::IsTrue(ParseJsonDocument(updatedPeek, parsed));
            Assert::IsNull(parsed.FindAtPath({ "properties", "ActivationShortcut", "value" }));
            Assert::IsNotNull(parsed.FindAtPath({ "properties", "ActivationShortcut", "code" }));
            Assert::IsNotNull(parsed.FindObjectField("customTop"));
            Assert::IsNotNull(parsed.FindAtPath({ "properties", "OtherProp", "value" }));
            Assert::IsTrue(newPeek == ReadModuleHotkey(updatedPeek, peekRow));

            // Int read/write supports wrapped write and both bare/wrapped read.
            const std::string updatedGm = WriteModuleIntPropInJson(R"({"name":"GrabAndMove","keep":true,"properties":{}})", L"GrabAndMove", gmRow, 1);
            Assert::IsTrue(ParseJsonDocument(updatedGm, parsed));
            Assert::IsNotNull(parsed.FindAtPath({ "properties", "modifierKey", "value" }));
            Assert::IsNotNull(parsed.FindObjectField("keep"));
            Assert::AreEqual(1, ReadModuleIntProp(updatedGm, gmRow));
            Assert::AreEqual(1, ReadModuleIntProp(R"({"properties":{"modifierKey":1}})", gmRow));
            Assert::AreEqual(0, ReadModuleIntProp(R"({"properties":{"modifierKey":"bad"}})", gmRow));

            // Bool read/write supports wrapped write and both bare/wrapped read.
            const std::string updatedSg = WriteModuleBoolPropInJson("", L"Shortcut Guide", sgBoolRow, true);
            Assert::IsTrue(ParseJsonDocument(updatedSg, parsed));
            Assert::IsNotNull(parsed.FindAtPath({ "properties", "use_legacy_press_win_key_behavior", "value" }));
            Assert::IsTrue(ReadModuleBoolProp(updatedSg, sgBoolRow));
            Assert::IsTrue(ReadModuleBoolProp(R"({"properties":{"use_legacy_press_win_key_behavior":true}})", sgBoolRow));
            Assert::IsFalse(ReadModuleBoolProp(R"({"properties":{"use_legacy_press_win_key_behavior":123}})", sgBoolRow));
        }

        TEST_METHOD(ResetModuleShortcutsRestoresEveryRowAndKeepsOtherSettings)
        {
            for (const ModuleDescriptor& mod : GetModuleCatalog())
            {
                const std::vector<size_t> indices = GetShortcutRowIndicesForModule(mod.settingsKey);
                std::string json = R"({"name":"x","keepTop":7,"properties":{"unrelated":{"value":"keep-me"}}})";
                for (const size_t index : indices)
                {
                    const ShortcutRowDescriptor& row = GetShortcutRows()[index];
                    switch (row.kind)
                    {
                    case ShortcutRowKind::Chord:
                        json = WriteModuleHotkeyInJson(json, mod.settingsKey, row, HotkeyChord{ true, true, true, true, 0x87U });
                        Assert::IsFalse(ReadModuleHotkey(json, row) == row.defaultChord);
                        break;
                    case ShortcutRowKind::Enum:
                        json = WriteModuleIntPropInJson(json, mod.settingsKey, row, row.defaultIntValue + 1);
                        break;
                    case ShortcutRowKind::Bool:
                        json = WriteModuleBoolPropInJson(json, mod.settingsKey, row, !row.defaultBoolValue);
                        break;
                    }
                }

                const std::string reset = ResetModuleShortcutsInJson(json, mod.settingsKey);
                for (const size_t index : indices)
                {
                    const ShortcutRowDescriptor& row = GetShortcutRows()[index];
                    switch (row.kind)
                    {
                    case ShortcutRowKind::Chord:
                        Assert::IsTrue(ReadModuleHotkey(reset, row) == row.defaultChord);
                        break;
                    case ShortcutRowKind::Enum:
                        Assert::AreEqual(row.defaultIntValue, ReadModuleIntProp(reset, row));
                        break;
                    case ShortcutRowKind::Bool:
                        Assert::AreEqual(row.defaultBoolValue, ReadModuleBoolProp(reset, row));
                        break;
                    }
                }

                JsonValue parsed;
                Assert::IsTrue(ParseJsonDocument(reset, parsed));
                Assert::IsNotNull(parsed.FindObjectField("keepTop"));
                std::string kept;
                Assert::IsTrue(parsed.FindAtPath({ "properties", "unrelated", "value" })->TryGetString(kept));
                Assert::AreEqual(std::string("keep-me"), kept);
            }
        }

        TEST_METHOD(RunnerIpcBuildersEmitValidExpectedEnvelopes)
        {
            const std::string moduleSettings = R"({"name":"AlwaysOnTop","version":"1.0","properties":{"round-corners-enabled":{"value":true}}})";
            const std::string powertoysIpc = BuildRunnerPowertoysIpcJson(L"AlwaysOnTop", moduleSettings);
            JsonValue parsed;
            Assert::IsTrue(ParseJsonDocument(powertoysIpc, parsed));
            Assert::IsNotNull(parsed.FindAtPath({ "powertoys", "AlwaysOnTop", "properties", "round-corners-enabled", "value" }));

            // Malformed settings JSON still yields a valid skeleton envelope.
            const std::string fallbackIpc = BuildRunnerPowertoysIpcJson(L"Peek", "{bad");
            Assert::IsTrue(ParseJsonDocument(fallbackIpc, parsed));
            Assert::IsNotNull(parsed.FindAtPath({ "powertoys", "Peek", "properties" }));

            const std::string statusIpc = BuildRunnerModuleStatusIpcJson(L"Shortcut Guide", false);
            Assert::IsTrue(ParseJsonDocument(statusIpc, parsed));
            bool enabled = true;
            Assert::IsNotNull(parsed.FindAtPath({ "module_status", "Shortcut Guide" }));
            Assert::IsTrue(parsed.FindAtPath({ "module_status", "Shortcut Guide" })->TryGetBool(enabled));
            Assert::IsFalse(enabled);
        }
    };

    TEST_CLASS(SettingsModelTests)
    {
    public:
        TEST_METHOD(GridHasRoomForEveryModule)
        {
            Assert::AreEqual(16, kGridSlotCount);
            Assert::AreEqual(14, kModuleCount);
        }

        TEST_METHOD(DefaultCatalogMatchesExact16Slots)
        {
            const auto slots = BuildDefaultGridSlots();
            const auto catalog = GetModuleCatalog();

            for (size_t i = 0; i < catalog.size(); ++i)
            {
                Assert::IsTrue(slots[i].occupied);
                Assert::AreEqual(std::wstring(catalog[i].displayName), slots[i].displayName);
                Assert::AreEqual(std::wstring(catalog[i].settingsKey), slots[i].settingsKey);
                Assert::AreEqual(std::wstring(catalog[i].dllFileName), slots[i].dllFileName);
                Assert::AreEqual(catalog[i].defaultEnabled, slots[i].defaultEnabled);
                Assert::AreEqual(catalog[i].defaultEnabled, slots[i].enabled);
                Assert::AreEqual(catalog[i].atlasIndex, slots[i].atlasIndex);
                Assert::IsFalse(slots[i].built);
            }

            Assert::AreEqual(25, slots[4].accent.atlasIndex);
            Assert::AreEqual(0x005CE6U, slots[4].accent.colorOnRgb);
            Assert::AreEqual(0x38B6FFU, slots[4].accent.colorOffRgb);

            for (size_t i = catalog.size(); i < slots.size(); ++i)
            {
                Assert::IsFalse(slots[i].occupied);
                Assert::IsTrue(slots[i].displayName.empty());
                Assert::IsTrue(slots[i].settingsKey.empty());
                Assert::IsTrue(slots[i].dllFileName.empty());
                Assert::IsFalse(slots[i].built);
                Assert::AreEqual(-1, slots[i].atlasIndex);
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
                slots[8].enabled = true;
                slots[9].enabled = true;

                ApplyEnabledStatesFromJson(slots, input);

                for (size_t i = 0; i < 14; ++i)
                {
                    const bool expectedDefault = (i != 7 && i != 8 && i != 9);
                    Assert::AreEqual(expectedDefault, slots[i].enabled);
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
    "MouseWithoutBorders": true,
    "ZoomIt": true,
    "Image Resizer": false
  }
})";

            auto slots = BuildDefaultGridSlots();
            ApplyEnabledStatesFromJson(slots, json);

            Assert::IsFalse(slots[0].enabled);  // AlwaysOnTop
            Assert::IsTrue(slots[1].enabled);   // GrabAndMove (missing -> default true)
            Assert::IsFalse(slots[2].enabled);  // Shortcut Guide
            Assert::IsTrue(slots[3].enabled);   // Awake
            Assert::IsTrue(slots[4].enabled);   // ColorPicker (non-bool -> default true)
            Assert::IsFalse(slots[5].enabled);  // File Explorer
            Assert::IsTrue(slots[6].enabled);   // PowerDisplay (missing -> default true)
            Assert::IsTrue(slots[7].enabled);   // MouseWithoutBorders (explicit true)
            Assert::IsTrue(slots[8].enabled);   // ZoomIt (explicit true)
            Assert::IsFalse(slots[9].enabled);  // AltWindowCycle (missing -> default false)
            Assert::IsFalse(slots[12].enabled); // Image Resizer
            Assert::IsTrue(slots[13].enabled);  // DisplayToggle (missing -> default true)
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
            Assert::IsTrue(WriteFileUtf8Atomic((tempDir.path / L"PowerToys.DisplayToggleModuleInterface.dll").wstring(), "stub"));

            auto slots = BuildDefaultGridSlots();
            RefreshBuiltStatus(slots, tempDir.path.wstring());

            Assert::IsFalse(slots[0].built);
            Assert::IsTrue(slots[3].built);
            Assert::IsTrue(slots[4].built);
            Assert::IsFalse(slots[12].built);
            Assert::IsTrue(slots[13].built);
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

    TEST_CLASS(UpdaterModelTests)
    {
    public:
        TEST_METHOD(SemVerParsingAndComparison)
        {
            Updater::SemVer v{};
            Assert::IsTrue(Updater::TryParseSemVer("v1.2.3", v));
            Assert::AreEqual(1, v.major);
            Assert::AreEqual(2, v.minor);
            Assert::AreEqual(3, v.patch);

            Assert::IsTrue(Updater::TryParseSemVer("0.0.1.0", v));
            Assert::AreEqual(0, v.major);
            Assert::AreEqual(0, v.minor);
            Assert::AreEqual(1, v.patch);

            Assert::IsFalse(Updater::TryParseSemVer("not-a-version", v));

            Assert::IsTrue(Updater::CompareSemVerStrings("v0.0.1", "v1.0.0") < 0);
            Assert::IsTrue(Updater::CompareSemVerStrings("1.0.0", "v1.0.1") < 0);
            Assert::IsTrue(Updater::CompareSemVerStrings("1.0.9", "1.1.0") < 0);
            Assert::IsTrue(Updater::CompareSemVerStrings("v1.2.3", "1.2.3") == 0);
            Assert::IsTrue(Updater::CompareSemVerStrings("2.0.0", "1.9.9") > 0);
        }

        TEST_METHOD(ParseGitHubReleaseJsonSelectsMatchingArchZipAndSha)
        {
            constexpr std::string_view sampleJson = R"({
  "tag_name": "v1.0.0",
  "name": "Tailored PowerToys v1.0.0",
  "body": "Initial signed release.",
  "html_url": "https://github.com/YongHee-Kim/TailoredPowerToys/releases/tag/v1.0.0",
  "published_at": "2026-12-22T00:00:00Z",
  "assets": [
    {
      "name": "TailoredPowerToys-v1.0.0-ARM64.zip",
      "size": 123456,
      "browser_download_url": "https://github.com/YongHee-Kim/TailoredPowerToys/releases/download/v1.0.0/TailoredPowerToys-v1.0.0-ARM64.zip"
    },
    {
      "name": "TailoredPowerToys-v1.0.0-ARM64.zip.sha256",
      "size": 98,
      "browser_download_url": "https://github.com/YongHee-Kim/TailoredPowerToys/releases/download/v1.0.0/TailoredPowerToys-v1.0.0-ARM64.zip.sha256"
    },
    {
      "name": "TailoredPowerToys-v1.0.0-x64.zip",
      "size": 234567,
      "browser_download_url": "https://github.com/YongHee-Kim/TailoredPowerToys/releases/download/v1.0.0/TailoredPowerToys-v1.0.0-x64.zip"
    },
    {
      "name": "TailoredPowerToys-v1.0.0-x64.zip.sha256",
      "size": 96,
      "browser_download_url": "https://github.com/YongHee-Kim/TailoredPowerToys/releases/download/v1.0.0/TailoredPowerToys-v1.0.0-x64.zip.sha256"
    },
    {
      "name": "TailoredPowerToys-SigningCert.cer",
      "size": 800,
      "browser_download_url": "https://github.com/YongHee-Kim/TailoredPowerToys/releases/download/v1.0.0/TailoredPowerToys-SigningCert.cer"
    }
  ]
})";

            Updater::GitHubReleaseInfo info{};
            std::string err;
            Assert::IsTrue(Updater::ParseGitHubReleaseJson(sampleJson, "x64", info, err));
            Assert::IsTrue(err.empty());
            Assert::AreEqual(std::string("v1.0.0"), info.tagName);
            Assert::AreEqual(std::string("TailoredPowerToys-v1.0.0-x64.zip"), info.zipAssetName);
            Assert::AreEqual<int64_t>(234567, info.zipSizeBytes);
            Assert::AreEqual(std::string("TailoredPowerToys-v1.0.0-x64.zip.sha256"), info.sha256AssetName);

            Updater::GitHubReleaseInfo armInfo{};
            Assert::IsTrue(Updater::ParseGitHubReleaseJson(sampleJson, "ARM64", armInfo, err));
            Assert::IsTrue(err.empty());
            Assert::AreEqual(std::string("TailoredPowerToys-v1.0.0-ARM64.zip"), armInfo.zipAssetName);
            Assert::AreEqual<int64_t>(123456, armInfo.zipSizeBytes);
            Assert::AreEqual(std::string("TailoredPowerToys-v1.0.0-ARM64.zip.sha256"), armInfo.sha256AssetName);
        }

        TEST_METHOD(TryParseSha256TextExtractsLowercaseHex)
        {
            std::string hex;
            Assert::IsTrue(Updater::TryParseSha256Text(
                "ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789  TailoredPowerToys-v1.0.0-x64.zip\n",
                hex));
            Assert::AreEqual(
                std::string("abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789"),
                hex);

            Assert::IsFalse(Updater::TryParseSha256Text("too-short-hash", hex));
        }

        TEST_METHOD(PlainReleaseNotesDropsMarkdownMarks)
        {
            Assert::AreEqual(
                std::string("New modules\n- Peek: press Ctrl+Space, #1\n  a * b\n"),
                Updater::PlainReleaseNotes("### New modules\r\n- **Peek**: press `Ctrl+Space`, #1\r\n  a * b\r\n"));
            Assert::AreEqual(std::string(), Updater::PlainReleaseNotes(""));
        }

        TEST_METHOD(BuildSwapperScriptEscapesSingleQuotes)
        {
            const std::wstring script = Updater::BuildSwapperPowerShellScript(
                L"C:\\Temp\\Bob's Update\\pkg.zip",
                L"C:\\Program Files\\TailoredPowerToys",
                L"C:\\Temp\\staging",
                L"C:\\Temp\\update.log");
            Assert::IsTrue(script.find(L"Bob''s Update") != std::wstring::npos);
            Assert::IsTrue(script.find(L"Expand-Archive -LiteralPath") != std::wstring::npos);
            Assert::IsTrue(script.find(L"Move-Item -LiteralPath $dest -Destination $aside") != std::wstring::npos);
            Assert::IsTrue(script.find(L"*.update-old") != std::wstring::npos);
            Assert::IsTrue(script.find(L"WScript.Shell") != std::wstring::npos);
            Assert::IsTrue(script.find(L"PowerToys.exe") != std::wstring::npos);
        }
    };

    TEST_CLASS(LocalizationTests)
    {
    public:
        TEST_METHOD(LanguageJsonRoundTripAndEffectiveLocaleResolution)
        {
            ScopedTempDir tempDir(L"PowerToysSettingsUILang");

            // Missing language.json defaults to empty (system default).
            Assert::AreEqual(std::string{}, ReadLanguagePreference(tempDir.path.wstring()));

            // Write ko-KR and read back.
            Assert::IsTrue(WriteLanguagePreference(tempDir.path.wstring(), kLocaleKorean));
            Assert::AreEqual(std::string("ko-KR"), ReadLanguagePreference(tempDir.path.wstring()));

            // Write en-US and read back.
            Assert::IsTrue(WriteLanguagePreference(tempDir.path.wstring(), kLocaleEnglish));
            Assert::AreEqual(std::string("en-US"), ReadLanguagePreference(tempDir.path.wstring()));

            // Write empty string (system default).
            Assert::IsTrue(WriteLanguagePreference(tempDir.path.wstring(), ""));
            Assert::AreEqual(std::string{}, ReadLanguagePreference(tempDir.path.wstring()));

            // Resolution rules.
            const unsigned short koLangId = MAKELANGID(LANG_KOREAN, SUBLANG_KOREAN);
            const unsigned short enLangId = MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
            const unsigned short jaLangId = MAKELANGID(LANG_JAPANESE, SUBLANG_JAPANESE_JAPAN);

            Assert::AreEqual(std::string("ko-KR"), ResolveEffectiveLocale("", koLangId));
            Assert::AreEqual(std::string("en-US"), ResolveEffectiveLocale("", enLangId));
            Assert::AreEqual(std::string("en-US"), ResolveEffectiveLocale("", jaLangId));
            Assert::AreEqual(std::string("en-US"), ResolveEffectiveLocale("en-US", koLangId));
            Assert::AreEqual(std::string("ko-KR"), ResolveEffectiveLocale("ko-KR", enLangId));
        }

        TEST_METHOD(LocalizationTableFallbackFormattingAndLabels)
        {
            LocalizationTable table;
            constexpr std::string_view enJson = R"({
  "greeting": "Hello {0}, slot {1}",
  "only_en": "English Only"
})";
            constexpr std::string_view koJson = R"({
  "greeting": "슬롯 {1}의 {0}님 안녕하세요"
})";

            Assert::IsTrue(table.LoadFromJson(enJson, koJson, "ko-KR"));
            Assert::AreEqual(std::string("ko-KR"), table.ActiveLocale());
            Assert::AreEqual(std::string("English Only"), std::string(table.Get("only_en")));
            Assert::AreEqual(std::string("missing.key"), std::string(table.Get("missing.key")));
            Assert::AreEqual(
                std::string("슬롯 3의 Kim님 안녕하세요"),
                table.Format("greeting", { "Kim", "3" }));
            Assert::AreEqual(
                std::string("English Only###StableId"),
                table.Label("only_en", "StableId"));
        }

        TEST_METHOD(BundledEnUsAndKoKrDatafilesHaveFullKeyParity)
        {
            const std::filesystem::path i18nDir =
                std::filesystem::path(__FILE__).parent_path().parent_path() / L"SettingsUI" / L"Resources" / L"i18n";

            std::string enUtf8;
            std::string koUtf8;
            Assert::IsTrue(ReadFileUtf8((i18nDir / L"en-US.json").wstring(), enUtf8));
            Assert::IsTrue(ReadFileUtf8((i18nDir / L"ko-KR.json").wstring(), koUtf8));

            JsonValue enRoot;
            JsonValue koRoot;
            Assert::IsTrue(ParseJsonDocument(enUtf8, enRoot));
            Assert::IsTrue(ParseJsonDocument(koUtf8, koRoot));
            Assert::IsTrue(enRoot.type == JsonType::Object);
            Assert::IsTrue(koRoot.type == JsonType::Object);

            std::set<std::string> enKeys;
            std::set<std::string> koKeys;
            for (const auto& [k, v] : enRoot.objectValue)
            {
                std::string s;
                Assert::IsTrue(v.TryGetString(s));
                Assert::IsFalse(s.empty());
                enKeys.insert(k);
            }
            for (const auto& [k, v] : koRoot.objectValue)
            {
                std::string s;
                Assert::IsTrue(v.TryGetString(s));
                Assert::IsFalse(s.empty());
                koKeys.insert(k);
            }

            Assert::AreEqual(enKeys.size(), koKeys.size());
            Assert::IsTrue(enKeys == koKeys);

            // Verify every module and shortcut row has a corresponding localization key.
            for (const auto& mod : GetModuleCatalog())
            {
                const std::string keyBase = "module." + WideToUtf8(mod.settingsKey);
                Assert::IsTrue(enKeys.contains(keyBase + ".name"));
                Assert::IsTrue(enKeys.contains(keyBase + ".desc"));
            }
            for (const auto& row : GetShortcutRows())
            {
                const std::string key = "shortcut." + WideToUtf8(row.moduleKey) + "." + WideToUtf8(row.propertyKey);
                Assert::IsTrue(enKeys.contains(key));
            }
        }
    };
}
