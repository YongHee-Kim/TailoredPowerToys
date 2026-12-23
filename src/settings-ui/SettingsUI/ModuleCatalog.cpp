#include "ModuleCatalog.h"

#include <array>

namespace SettingsGui
{
    namespace
    {
        constexpr std::array<EnumOption, 2> kGrabAndMoveModifierOptions = { {
            { 0, L"Alt" },
            { 1, L"Win" }
        } };

        constexpr std::array<EnumOption, 3> kGrabAndMoveResizeModifierOptions = { {
            { 0, L"Ctrl" },
            { 1, L"Shift" },
            { 2, L"Off" }
        } };

        constexpr std::array<EnumOption, 4> kMwbEasyMouseOptions = { {
            { 0, L"Disabled" },
            { 1, L"Enabled" },
            { 2, L"Enabled (hold Ctrl)" },
            { 3, L"Enabled (hold Shift)" }
        } };

        constexpr std::array<ModuleDescriptor, kModuleCount> kModules = { {
            {
                L"AlwaysOnTop",
                L"Always On Top",
                L"PowerToys.AlwaysOnTopModuleInterface.dll",
                L"always_on_top",
                0,
                {},
                true,
                L"Pin windows above other windows and adjust window opacity."
            },
            {
                L"GrabAndMove",
                L"Grab And Move",
                L"PowerToys.GrabAndMoveModuleInterface.dll",
                L"grab_and_move",
                1,
                {},
                true,
                L"Move and resize windows from anywhere inside the client area."
            },
            {
                L"Shortcut Guide",
                L"Shortcut Guide",
                L"PowerToys.ShortcutGuideModuleInterface.dll",
                L"shortcut_guide",
                2,
                {},
                true,
                L"Show the keyboard shortcuts of the app you are using, and of Windows."
            },
            {
                L"Awake",
                L"Awake",
                L"PowerToys.AwakeModuleInterface.dll",
                L"awake",
                3,
                {},
                true,
                L"Keep the system awake on demand without altering power plans."
            },
            {
                L"ColorPicker",
                L"Color Picker",
                L"PowerToys.ColorPicker.dll",
                L"color_picker",
                4,
                { 25, 0x005CE6U, 0x38B6FFU },
                true,
                L"Sample screen colors and copy formatted values to the clipboard."
            },
            {
                L"File Explorer",
                L"File Explorer Add-ons",
                L"PowerToys.powerpreview.dll",
                L"file_explorer",
                5,
                {},
                true,
                L"Enable preview pane and thumbnail handlers in File Explorer."
            },
            {
                L"PowerDisplay",
                L"Power Display",
                L"PowerToys.PowerDisplayModuleInterface.dll",
                L"power_display",
                6,
                {},
                true,
                L"Control monitor brightness and display settings from a flyout."
            },
            {
                L"MouseWithoutBorders",
                L"Mouse Without Borders",
                L"PowerToys.MouseWithoutBordersModuleInterface.dll",
                L"mouse_without_borders",
                7,
                {},
                false,
                L"Share mouse, keyboard, and clipboard across multiple PCs."
            },
            {
                L"ZoomIt",
                L"ZoomIt",
                L"PowerToys.ZoomItModuleInterface.dll",
                L"zoomit",
                8,
                {},
                false,
                L"Zoom, annotate, record, snip, and run break timers on screen."
            },
            {
                L"AltWindowCycle",
                L"Window Hopper",
                L"PowerToys.AltWindowCycle.dll",
                L"window_hopper",
                9,
                {},
                false,
                L"Cycle between windows of the current application."
            },
            {
                L"Peek",
                L"Peek",
                L"PowerToys.Peek.dll",
                L"peek",
                10,
                {},
                true,
                L"Preview selected File Explorer items instantaneously."
            },
            {
                L"PowerRename",
                L"PowerRename",
                L"PowerToys.PowerRenameExt.dll",
                L"powerrename",
                11,
                {},
                true,
                L"Bulk rename files with search, replace, and regular expressions."
            },
            {
                L"Image Resizer",
                L"Image Resizer",
                L"PowerToys.ImageResizerExt.dll",
                L"image_resizer",
                12,
                {},
                true,
                L"Batch resize images directly from the File Explorer context menu."
            },
            {
                L"DisplayToggle",
                L"Display Toggle",
                L"PowerToys.DisplayToggleModuleInterface.dll",
                L"display_toggle",
                26,
                {},
                true,
                L"Switch active display topology with a single keyboard chord."
            }
        } };

        constexpr std::array<ShortcutRowDescriptor, 34> kShortcutRows = { {
            // AlwaysOnTop (3)
            {
                L"AlwaysOnTop",
                L"hotkey",
                L"Pin / unpin window",
                ShortcutRowKind::Chord,
                true,
                { true, true, false, false, static_cast<uint32_t>('T') }
            },
            {
                L"AlwaysOnTop",
                L"increase-opacity-hotkey",
                L"Increase opacity",
                ShortcutRowKind::Chord,
                true,
                { true, true, false, false, 0xBBU }
            },
            {
                L"AlwaysOnTop",
                L"decrease-opacity-hotkey",
                L"Decrease opacity",
                ShortcutRowKind::Chord,
                true,
                { true, true, false, false, 0xBDU }
            },
            // GrabAndMove (2)
            {
                L"GrabAndMove",
                L"modifierKey",
                L"Drag modifier",
                ShortcutRowKind::Enum,
                true,
                {},
                0,
                kGrabAndMoveModifierOptions,
                false
            },
            {
                L"GrabAndMove",
                L"oppositeResizeModifier",
                L"Opposite-resize modifier",
                ShortcutRowKind::Enum,
                true,
                {},
                0,
                kGrabAndMoveResizeModifierOptions,
                false
            },
            // Shortcut Guide (2)
            {
                L"Shortcut Guide",
                L"open_shortcutguide",
                L"Open shortcut guide",
                ShortcutRowKind::Chord,
                false,
                { true, false, false, true, 0xBFU }
            },
            {
                L"Shortcut Guide",
                L"use_legacy_press_win_key_behavior",
                L"Hold Win key to open",
                ShortcutRowKind::Bool,
                true,
                {},
                0,
                {},
                false
            },
            // ColorPicker (1)
            {
                L"ColorPicker",
                L"ActivationShortcut",
                L"Pick a color",
                ShortcutRowKind::Chord,
                false,
                { true, false, false, true, static_cast<uint32_t>('C') }
            },
            // PowerDisplay (1)
            {
                L"PowerDisplay",
                L"activation_shortcut",
                L"Open monitor flyout",
                ShortcutRowKind::Chord,
                false,
                { true, true, false, true, static_cast<uint32_t>('P') }
            },
            // MouseWithoutBorders (10)
            {
                L"MouseWithoutBorders",
                L"EasyMouse",
                L"Switch at screen edge",
                ShortcutRowKind::Enum,
                true,
                {},
                1,
                kMwbEasyMouseOptions,
                false
            },
            {
                L"MouseWithoutBorders",
                L"SwitchToMachine1Shortcut",
                L"Switch to machine 1",
                ShortcutRowKind::Chord,
                false,
                { false, true, true, false, 0x70U }
            },
            {
                L"MouseWithoutBorders",
                L"SwitchToMachine2Shortcut",
                L"Switch to machine 2",
                ShortcutRowKind::Chord,
                false,
                { false, true, true, false, 0x71U }
            },
            {
                L"MouseWithoutBorders",
                L"SwitchToMachine3Shortcut",
                L"Switch to machine 3",
                ShortcutRowKind::Chord,
                false,
                { false, true, true, false, 0x72U }
            },
            {
                L"MouseWithoutBorders",
                L"SwitchToMachine4Shortcut",
                L"Switch to machine 4",
                ShortcutRowKind::Chord,
                false,
                { false, true, true, false, 0x73U }
            },
            {
                L"MouseWithoutBorders",
                L"CycleMachineShortcut",
                L"Cycle linked PCs",
                ShortcutRowKind::Chord,
                false,
                { false, false, false, false, 0U }
            },
            {
                L"MouseWithoutBorders",
                L"ToggleEasyMouseShortcut",
                L"Toggle Easy Mouse",
                ShortcutRowKind::Chord,
                false,
                { true, true, true, false, static_cast<uint32_t>('E') }
            },
            {
                L"MouseWithoutBorders",
                L"LockMachineShortcut",
                L"Lock all machines",
                ShortcutRowKind::Chord,
                false,
                { true, true, true, false, static_cast<uint32_t>('L') }
            },
            {
                L"MouseWithoutBorders",
                L"ReconnectShortcut",
                L"Reconnect",
                ShortcutRowKind::Chord,
                false,
                { true, true, true, false, static_cast<uint32_t>('R') }
            },
            {
                L"MouseWithoutBorders",
                L"Switch2AllPCShortcut",
                L"Switch to all-PC mode",
                ShortcutRowKind::Chord,
                false,
                { false, false, false, false, 0U }
            },
            // DisplayToggle (1)
            {
                L"DisplayToggle",
                L"activation_shortcut",
                L"Toggle display topology",
                ShortcutRowKind::Chord,
                false,
                { true, true, false, true, static_cast<uint32_t>('D') }
            },
            // ZoomIt (11)
            {
                L"ZoomIt",
                L"ToggleKey",
                L"Zoom toggle",
                ShortcutRowKind::Chord,
                true,
                { false, true, false, false, static_cast<uint32_t>('1') }
            },
            {
                L"ZoomIt",
                L"DrawToggleKey",
                L"Draw without zoom",
                ShortcutRowKind::Chord,
                true,
                { false, true, false, false, static_cast<uint32_t>('2') }
            },
            {
                L"ZoomIt",
                L"BreakTimerKey",
                L"Break timer",
                ShortcutRowKind::Chord,
                true,
                { false, true, false, false, static_cast<uint32_t>('3') }
            },
            {
                L"ZoomIt",
                L"LiveZoomToggleKey",
                L"LiveZoom",
                ShortcutRowKind::Chord,
                true,
                { false, true, false, false, static_cast<uint32_t>('4') }
            },
            {
                L"ZoomIt",
                L"RecordToggleKey",
                L"Record screen",
                ShortcutRowKind::Chord,
                true,
                { false, true, false, false, static_cast<uint32_t>('5') }
            },
            {
                L"ZoomIt",
                L"SnipToggleKey",
                L"Snip",
                ShortcutRowKind::Chord,
                true,
                { false, true, false, false, static_cast<uint32_t>('6') }
            },
            {
                L"ZoomIt",
                L"SnipSaveToggleKey",
                L"Snip and save",
                ShortcutRowKind::Chord,
                true,
                { false, true, false, true, static_cast<uint32_t>('6') }
            },
            {
                L"ZoomIt",
                L"SnipOcrToggleKey",
                L"Snip OCR",
                ShortcutRowKind::Chord,
                true,
                { false, true, true, false, static_cast<uint32_t>('6') }
            },
            {
                L"ZoomIt",
                L"DemoTypeToggleKey",
                L"DemoType",
                ShortcutRowKind::Chord,
                true,
                { false, true, false, false, static_cast<uint32_t>('7') }
            },
            {
                L"ZoomIt",
                L"SnipPanoramaToggleKey",
                L"Snip panorama",
                ShortcutRowKind::Chord,
                true,
                { false, true, false, false, static_cast<uint32_t>('8') }
            },
            {
                L"ZoomIt",
                L"MirrorToggleKey",
                L"Mirror",
                ShortcutRowKind::Chord,
                true,
                { false, true, false, false, static_cast<uint32_t>('9') }
            },
            // AltWindowCycle (2)
            {
                L"AltWindowCycle",
                L"next_window_shortcut",
                L"Next window",
                ShortcutRowKind::Chord,
                false,
                { false, false, true, false, 0xC0U }
            },
            {
                L"AltWindowCycle",
                L"previous_window_shortcut",
                L"Previous window",
                ShortcutRowKind::Chord,
                false,
                { false, false, true, true, 0xC0U }
            },
            // Peek (1)
            {
                L"Peek",
                L"ActivationShortcut",
                L"Peek selected file",
                ShortcutRowKind::Chord,
                false,
                { false, true, false, false, 0x20U }
            }
        } };
    }

    std::span<const ModuleDescriptor> GetModuleCatalog() noexcept
    {
        return kModules;
    }

    const ModuleDescriptor* FindModuleDescriptor(std::wstring_view settingsKey) noexcept
    {
        for (const auto& module : kModules)
        {
            if (module.settingsKey == settingsKey)
            {
                return &module;
            }
        }
        return nullptr;
    }

    int FindDefaultSlotIndex(std::wstring_view settingsKey) noexcept
    {
        for (size_t i = 0; i < kModules.size(); ++i)
        {
            if (kModules[i].settingsKey == settingsKey)
            {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    std::span<const ShortcutRowDescriptor> GetShortcutRows() noexcept
    {
        return kShortcutRows;
    }

    std::vector<size_t> GetShortcutRowIndicesForModule(std::wstring_view settingsKey)
    {
        std::vector<size_t> indices;
        for (size_t i = 0; i < kShortcutRows.size(); ++i)
        {
            if (kShortcutRows[i].moduleKey == settingsKey)
            {
                indices.push_back(i);
            }
        }
        return indices;
    }
}
