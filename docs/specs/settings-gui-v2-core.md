# Spec: Settings GUI v2 Pure Core & Module Settings Helpers (`TS.6`)

## Scope & Constraints
- **Allowed directory ONLY:** `src/settings-ui/`
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `vcpkg.json`, `NOTICE.md`, `docs/`, `src/common/`, `src/runner/`, or any module directory.
- **Branch isolation:** Do **NOT** inspect `main` or git history. Work strictly from files on `tailored` and this spec.
- **Target OS & Arch:** Windows 11 only (`10.0.22000.0` min, `10.0.26100.0` SDK), `x64` and `ARM64` only. Pure native C++23 (`stdcpplatest`, `/W4 /WX`, Code Analysis enabled via `Cpp.Build.props`). Zero C#, zero .NET, zero ATL.
- **Pure logic modules** (`JsonDoc`, `Hotkey`, `ModuleCatalog`, `GridLayout`, `SettingsModel`) must have **zero** ImGui, WinRT, or Win32 GUI dependencies and compile with `PrecompiledHeader=NotUsing` in both `SettingsUI.vcxproj` and `SettingsUI.UnitTests.vcxproj`.
- Keep `SettingsUI/main.cpp` compiling cleanly after updating `SettingsModel` constants (`4×4`, `16` slots, `14` modules); `TS.8a` will replace the UI immediately afterward.

## Pure Modules to Create / Update in `src/settings-ui/SettingsUI/`

### 1. `JsonDoc.h` / `JsonDoc.cpp`
Generalize the existing strict RFC-8259 parser/serializer currently inside `SettingsModel.cpp`:
- `enum class JsonType { Null, Bool, Number, String, Array, Object };`
- `struct JsonValue`:
  - `type`, `boolValue`, `rawNumber`, `stringValue`, `arrayValue`, `objectValue` (`std::vector<std::pair<std::string, JsonValue>>`, preserving insertion order).
  - Static factories: `MakeNull()`, `MakeBool(bool)`, `MakeNumber(std::string)`, `MakeInt(int64_t)`, `MakeDouble(double)` (or raw formatting), `MakeString(std::string)`, `MakeArray()`, `MakeObject()`.
  - Object lookup/mutation helpers: `FindObjectField(std::string_view key) const noexcept` (returns last match per JSON semantics), `FindOrCreateObjectField(std::string_view key)` (collapses duplicates while keeping first slot's order), `SetObjectField(std::string_view key, JsonValue val)`.
  - Path helpers: `FindAtPath(std::initializer_list<std::string_view> path) const noexcept`, `SetAtPath(std::initializer_list<std::string_view> path, JsonValue val)` (creates intermediate objects as needed).
  - `TryGetBool`, `TryGetInt64`, `TryGetDouble`, `TryGetString` convenience accessors.
- Free helpers:
  - `std::string_view StripUtf8Bom(std::string_view input) noexcept;`
  - `bool ParseJsonDocument(std::string_view utf8Json, JsonValue& outRoot);` (strict RFC-8259, max depth `128`, rejects trailing commas, leading zeros, lone surrogates, unescaped control chars).
  - `std::string SerializeJsonDocument(const JsonValue& root);` (pretty 2-space indent, no BOM, `\n` line endings, trailing `\n`).
  - `std::string WideToUtf8(std::wstring_view wide);`
  - `std::wstring Utf8ToWide(std::string_view utf8);`

### 2. `Hotkey.h` / `Hotkey.cpp`
Value type and pure logic for shortcut chords:
- `struct HotkeyChord { bool win = false; bool ctrl = false; bool alt = false; bool shift = false; uint32_t code = 0; bool operator==(const HotkeyChord&) const noexcept = default; };`
- `bool IsModifierVk(uint32_t vk) noexcept;` (`VK_SHIFT`, `VK_LSHIFT`, `VK_RSHIFT`, `VK_CONTROL`, `VK_LCONTROL`, `VK_RCONTROL`, `VK_MENU`, `VK_LMENU`, `VK_RMENU`, `VK_LWIN`, `VK_RWIN`).
- `bool IsUnassigned(const HotkeyChord& chord) noexcept;` (`chord.code == 0`).
- `bool HasAnyModifier(const HotkeyChord& chord) noexcept;`
- `bool IsFunctionKeyAllowedAlone(uint32_t vk) noexcept;` (`0x7C..0x87`, i.e., `F13..F24`).
- `bool IsValidBinding(const HotkeyChord& chord) noexcept;` — returns `true` if unassigned (`code == 0`), OR non-modifier VK (`1..255`) with `>= 1` modifier, OR `F13..F24` alone.
- `std::string VkCodeToKeyName(uint32_t vk);` — handles `A..Z`, `0..9`, `F1..F24`, `SPACE`, `TAB`, `ENTER`, `ESC`, `BACKSPACE`, `DELETE`, `INS`, `HOME`, `END`, `PGUP`, `PGDN`, `LEFT`, `UP`, `RIGHT`, `DOWN`, OEM keys:
  - `0xBA` → `;`, `0xBB` → `=`, `0xBC` → `,`, `0xBD` → `-`, `0xBE` → `.`, `0xBF` → `/`, `0xC0` → `` ` ``, `0xDB` → `[`, `0xDC` → `\`, `0xDD` → `]`, `0xDE` → `'`, fallback `0xNN` uppercase hex.
- `std::vector<std::string> ToChips(const HotkeyChord& chord);` — uppercase chips in order `WIN`, `CTRL`, `ALT`, `SHIFT`, `<KEY>`, or empty vector if unassigned.
- `std::string ToDisplayString(const HotkeyChord& chord);` — joins chips with `+` (e.g., `WIN+CTRL+T`, ``ALT+` ``), or `"— UNASSIGNED —"` when unassigned.
- `bool TryParseHotkeyFromJson(const JsonValue& node, HotkeyChord& outChord);` — accepts **both** bare (`{win,ctrl,alt,shift,code}`) and wrapped (`{"value":{win,ctrl,alt,shift,code}}`) objects cleanly! Rejects out-of-range `code` (`<0` or `>255`).
- `JsonValue SerializeHotkeyToJson(const HotkeyChord& chord, bool wrappedInValue);` — writes `"win"`, `"ctrl"`, `"alt"`, `"shift"`, `"code"`, `"key"` (`VkCodeToKeyName(code)` or `""` if unassigned).
- Conflict detection:
  ```cpp
  struct HotkeyBindingEntry
  {
      size_t rowIndex = 0;
      std::wstring moduleKey;
      std::wstring moduleDisplayName;
      std::wstring actionLabel;
      HotkeyChord chord;
  };
  struct HotkeyConflict
  {
      size_t rowIndex = 0;
      std::vector<size_t> conflictingRowIndices;
  };
  std::vector<HotkeyConflict> FindInternalConflicts(std::span<const HotkeyBindingEntry> entries);
  ```
  Ignores unassigned chords and self (`i == j`). Two assigned chords conflict iff `win`, `ctrl`, `alt`, `shift`, and `code` are all equal.

### 3. `ModuleCatalog.h` / `ModuleCatalog.cpp`
Single source of truth for the **14 modules** and all **Shortcut Ledger** rows:
- `inline constexpr int kModuleCount = 14;`
- `struct IconAccentInfo { int atlasIndex = -1; uint32_t colorOnRgb = 0; uint32_t colorOffRgb = 0; };` (`0x00RRGGBB` — `color_picker`: index `25`, `colorOnRgb = 0x005CE6`, `colorOffRgb = 0x38B6FF`).
- `struct EnumOption { int value = 0; std::wstring_view label; };`
- `enum class ShortcutRowKind : uint8_t { Chord, Enum, Bool };`
- `struct ShortcutRowDescriptor`:
  - `std::wstring_view moduleKey;`
  - `std::wstring_view propertyKey;`
  - `std::wstring_view actionLabel;`
  - `ShortcutRowKind kind = ShortcutRowKind::Chord;`
  - `bool wrappedInValue = false;` (exact JSON write shape matching each module's parser!)
  - `HotkeyChord defaultChord{};` (for `Chord`)
  - `int defaultIntValue = 0;` + `std::span<const EnumOption> enumOptions{};` (for `Enum`)
  - `bool defaultBoolValue = false;` (for `Bool`)
- `struct ModuleDescriptor`:
  - `std::wstring_view settingsKey;` (matches Runner `knownModules[]` and folder under `%LOCALAPPDATA%\TailoredPowerToys\`)
  - `std::wstring_view displayName;`
  - `std::wstring_view dllFileName;`
  - `std::wstring_view iconId;`
  - `int atlasIndex = -1;`
  - `IconAccentInfo accent{};`
  - `bool defaultEnabled = true;`
  - `std::wstring_view description;`

**Exact 14 Modules (default grid indices `0..13`):**
| # | `settingsKey` | `displayName` | `dllFileName` | `iconId` | `atlasIndex` | `defaultEnabled` |
| --- | --- | --- | --- | --- | ---: | --- |
| 0 | `AlwaysOnTop` | `Always On Top` | `PowerToys.AlwaysOnTopModuleInterface.dll` | `always_on_top` | 0 | `true` |
| 1 | `GrabAndMove` | `Grab And Move` | `PowerToys.GrabAndMoveModuleInterface.dll` | `grab_and_move` | 1 | `true` |
| 2 | `Shortcut Guide` | `Shortcut Guide` | `PowerToys.ShortcutGuideModuleInterface.dll` | `shortcut_guide` | 2 | `true` |
| 3 | `Awake` | `Awake` | `PowerToys.AwakeModuleInterface.dll` | `awake` | 3 | `true` |
| 4 | `ColorPicker` | `Color Picker` | `PowerToys.ColorPicker.dll` | `color_picker` | 4 (accent 25, on `0x005CE6`, off `0x38B6FF`) | `true` |
| 5 | `File Explorer` | `File Explorer Add-ons` | `PowerToys.powerpreview.dll` | `file_explorer` | 5 | `true` |
| 6 | `PowerDisplay` | `Power Display` | `PowerToys.PowerDisplayModuleInterface.dll` | `power_display` | 6 | `true` |
| 7 | `MouseWithoutBorders` | `Mouse Without Borders` | `PowerToys.MouseWithoutBordersModuleInterface.dll` | `mouse_without_borders` | 7 | **`false`** |
| 8 | `ZoomIt` | `ZoomIt` | `PowerToys.ZoomItModuleInterface.dll` | `zoomit` | 8 | **`false`** |
| 9 | `AltWindowCycle` | `Window Hopper` | `PowerToys.AltWindowCycle.dll` | `window_hopper` | 9 | **`false`** |
| 10 | `Peek` | `Peek` | `PowerToys.Peek.dll` | `peek` | 10 | `true` |
| 11 | `PowerRename` | `PowerRename` | `PowerToys.PowerRenameExt.dll` | `powerrename` | 11 | `true` |
| 12 | `Image Resizer` | `Image Resizer` | `PowerToys.ImageResizerExt.dll` | `image_resizer` | 12 | `true` |
| 13 | `DisplayToggle` | `Display Toggle` | `PowerToys.DisplayToggleModuleInterface.dll` | `display_toggle` | 26 | `true` |

**Exact shortcut rows (34 total):**
- `AlwaysOnTop`:
  1. `hotkey` — Chord, `wrappedInValue=true`, `{win:true, ctrl:true, code:'T'}` (`0x54`), `"Pin / unpin window"`
  2. `increase-opacity-hotkey` — Chord, `wrappedInValue=true`, `{win:true, ctrl:true, code:0xBB}`, `"Increase opacity"`
  3. `decrease-opacity-hotkey` — Chord, `wrappedInValue=true`, `{win:true, ctrl:true, code:0xBD}`, `"Decrease opacity"`
- `GrabAndMove`:
  4. `modifierKey` — Enum, `wrappedInValue=true`, `{0:"Alt", 1:"Win"}`, default `0`, `"Drag modifier"`
  5. `oppositeResizeModifier` — Enum, `wrappedInValue=true`, `{0:"Ctrl", 1:"Shift", 2:"Off"}`, default `0`, `"Opposite-resize modifier"`
- `Shortcut Guide`:
  6. `open_shortcutguide` — Chord, `wrappedInValue=false`, `{win:true, shift:true, code:0xBF}`, `"Open shortcut guide"`
  7. `use_legacy_press_win_key_behavior` — Bool, `wrappedInValue=true`, default `false`, `"Hold Win key to open"`
- `ColorPicker`:
  8. `ActivationShortcut` — Chord, `wrappedInValue=false`, `{win:true, shift:true, code:'C'}` (`0x43`), `"Pick a color"`
- `PowerDisplay`:
  9. `activation_shortcut` — Chord, `wrappedInValue=false`, `{win:true, ctrl:true, shift:true, code:'P'}` (`0x50`), `"Open monitor flyout"`
- `MouseWithoutBorders`:
  10. `EasyMouse` — Enum, `wrappedInValue=true`, `{0:"Disabled", 1:"Enabled", 2:"Enabled (hold Ctrl)", 3:"Enabled (hold Shift)"}`, default `1`, `"Switch at screen edge"`
  11. `SwitchToMachine1Shortcut` — Chord, `wrappedInValue=false`, `{ctrl:true, alt:true, code:0x70}` (`F1`), `"Switch to machine 1"`
  12. `SwitchToMachine2Shortcut` — the same with `0x71` (`F2`), `"Switch to machine 2"`
  13. `SwitchToMachine3Shortcut` — the same with `0x72` (`F3`), `"Switch to machine 3"`
  14. `SwitchToMachine4Shortcut` — the same with `0x73` (`F4`), `"Switch to machine 4"`
  15. `CycleMachineShortcut` — Chord, `wrappedInValue=false`, `{code:0}` (unassigned), `"Cycle linked PCs"`
  16. `ToggleEasyMouseShortcut` — Chord, `wrappedInValue=false`, `{win:true, ctrl:true, alt:true, code:'E'}` (`0x45`), `"Toggle Easy Mouse"`
  17. `LockMachineShortcut` — Chord, `wrappedInValue=false`, `{win:true, ctrl:true, alt:true, code:'L'}` (`0x4C`), `"Lock all machines"`
  18. `ReconnectShortcut` — Chord, `wrappedInValue=false`, `{win:true, ctrl:true, alt:true, code:'R'}` (`0x52`), `"Reconnect"`
  19. `Switch2AllPCShortcut` — Chord, `wrappedInValue=false`, `{code:0}` (unassigned), `"Switch to all-PC mode"`
- `DisplayToggle`:
  20. `activation_shortcut` — Chord, `wrappedInValue=false`, `{win:true, ctrl:true, shift:true, code:'D'}` (`0x44`), `"Toggle display topology"`
- `ZoomIt` (all `wrappedInValue=true`, Chord):
  21. `ToggleKey` — `Ctrl+1` (`'1'`), `"Zoom toggle"`
  22. `DrawToggleKey` — `Ctrl+2` (`'2'`), `"Draw without zoom"`
  23. `BreakTimerKey` — `Ctrl+3` (`'3'`), `"Break timer"`
  24. `LiveZoomToggleKey` — `Ctrl+4` (`'4'`), `"LiveZoom"`
  25. `RecordToggleKey` — `Ctrl+5` (`'5'`), `"Record screen"`
  26. `SnipToggleKey` — `Ctrl+6` (`'6'`), `"Snip"`
  27. `SnipSaveToggleKey` — `Ctrl+Shift+6` (`'6'`), `"Snip and save"`
  28. `SnipOcrToggleKey` — `Ctrl+Alt+6` (`'6'`), `"Snip OCR"`
  29. `DemoTypeToggleKey` — `Ctrl+7` (`'7'`), `"DemoType"`
  30. `SnipPanoramaToggleKey` — `Ctrl+8` (`'8'`), `"Snip panorama"`
  31. `MirrorToggleKey` — `Ctrl+9` (`'9'`), `"Mirror"`
- `AltWindowCycle`:
  32. `next_window_shortcut` — Chord, `wrappedInValue=false`, `{alt:true, code:0xC0}`, `"Next window"`
  33. `previous_window_shortcut` — Chord, `wrappedInValue=false`, `{alt:true, shift:true, code:0xC0}`, `"Previous window"`
- `Peek`:
  34. `ActivationShortcut` — Chord, `wrappedInValue=false`, `{ctrl:true, code:0x20}`, `"Peek selected file"`
- `Awake`, `File Explorer`, `PowerRename` and `Image Resizer` have no rows.

Accessors:
- `std::span<const ModuleDescriptor> GetModuleCatalog() noexcept;`
- `const ModuleDescriptor* FindModuleDescriptor(std::wstring_view settingsKey) noexcept;`
- `int FindDefaultSlotIndex(std::wstring_view settingsKey) noexcept;`
- `std::span<const ShortcutRowDescriptor> GetShortcutRows() noexcept;`
- `std::vector<size_t> GetShortcutRowIndicesForModule(std::wstring_view settingsKey);`

### 4. `GridLayout.h` / `GridLayout.cpp`
- `inline constexpr int kGridSlotCount = 16;`
- `using GridSlots = std::array<std::wstring, kGridSlotCount>;`
- `struct UiState { GridSlots grid; bool bootSplash = false; bool sound = true; int volume = 50; };`
- Functions:
  - `GridSlots BuildDefaultGridOrder();` (slots `0..13` = catalog order, slots `14..15` = `L""`)
  - `void NormalizeGrid(GridSlots& grid);` (drops unknown keys, deduplicates keeping first occurrence, inserts missing catalog modules into first empty slots, always length `16`)
  - `bool MoveGridSlot(GridSlots& grid, int from, int to) noexcept;` (moves one module and shifts the ones in between; returns `false` if out of range or `from == to`)
  - `UiState ParseUiStateJson(std::string_view utf8Json);` (clamps `volume` to `[0, 100]`, calls `NormalizeGrid`)
  - `std::string SerializeUiStateJson(const UiState& state);` (writes `"version": 1`, `"palette": "overseer"`, `"scanlines": false`, `"grid"`, `"bootSplash"`, `"sound"`, `"volume"`)

### 5. `SettingsModel.h` / `SettingsModel.cpp`
- Update constants to re-export `kGridSlotCount=16`, `kModuleCount=14` from `GridLayout.h` / `ModuleCatalog.h`.
- Keep `kSettingsWindowClassName`, `kRunnerTrayWindowClassName`, `kRunnerCmdClosePowerToys = 40001`, `kRunnerCmdReloadSettings = 40008`.
- `struct ModuleSlotInfo`: keep existing fields (`occupied`, `displayName`, `settingsKey`, `dllFileName`, `enabled`, `built`, `defaultEnabled`) plus `int atlasIndex = -1; IconAccentInfo accent{};`.
- Update `BuildDefaultGridSlots()` to populate all 14 modules from `GetModuleCatalog()` (slots `14..15` empty). Also add `BuildGridSlotsFromOrder(const GridSlots& order)`.
- Delegate JSON parsing/serialization to `JsonDoc` (zero duplicate parser code!).
- Keep `ApplyEnabledStatesFromJson`, `ToggleModuleInJson`, `RefreshBuiltStatus`, `CountBuiltModules`, `ReadFileUtf8`, `WriteFileUtf8Atomic`.
- Add pure module-settings helpers (build skeleton `{"name":"<moduleKey>","version":"1.0","properties":{}}` if missing/empty/malformed; preserve ALL unrelated keys and properties):
  - `HotkeyChord ReadModuleHotkey(std::string_view utf8Json, const ShortcutRowDescriptor& row);`
  - `std::string WriteModuleHotkeyInJson(std::string_view existingUtf8Json, std::wstring_view moduleKey, const ShortcutRowDescriptor& row, const HotkeyChord& chord);`
  - `int ReadModuleIntProp(std::string_view utf8Json, const ShortcutRowDescriptor& row);` (accepts bare or wrapped)
  - `std::string WriteModuleIntPropInJson(std::string_view existingUtf8Json, std::wstring_view moduleKey, const ShortcutRowDescriptor& row, int value);`
  - `bool ReadModuleBoolProp(std::string_view utf8Json, const ShortcutRowDescriptor& row);` (accepts bare or wrapped)
  - `std::string WriteModuleBoolPropInJson(std::string_view existingUtf8Json, std::wstring_view moduleKey, const ShortcutRowDescriptor& row, bool value);`
  - `std::string BuildRunnerPowertoysIpcJson(std::wstring_view moduleKey, std::string_view moduleSettingsUtf8);` → `{"powertoys": {"<moduleKey>": <parsed moduleSettings>}}`
  - `std::string BuildRunnerModuleStatusIpcJson(std::wstring_view moduleKey, bool enabled);` → `{"module_status": {"<moduleKey>": true|false}}`
  - Note: for `PowerToys.Settings.exe` convenience, keep `WriteModuleHotkeyInJson` writing `{"value": {...}}` when `row.wrappedInValue` is `true`, and bare `{...}` when `row.wrappedInValue` is `false`. (Same for Int/Bool.)

## Unit Tests (`src/settings-ui/SettingsUI.UnitTests/`)
Add the new `.cpp` files (`JsonDoc.cpp`, `Hotkey.cpp`, `ModuleCatalog.cpp`, `GridLayout.cpp`) to `SettingsUI.UnitTests.vcxproj` with `PrecompiledHeader=NotUsing`.
Test thoroughly:
- **Catalog:** 14 modules, unique keys/DLLs/atlas indices, exact defaults (`MouseWithoutBorders`, `ZoomIt`, `AltWindowCycle` default `false`; others `true`), `ColorPicker` accent slot `25`, 34 shortcut rows with valid default bindings.
- **GridLayout:** default 16-slot order (14 occupied + 2 empty), `MoveGridSlot` (both directions, out-of-range, self no-op), `NormalizeGrid` (unknown keys dropped, duplicates removed, missing modules appended, short/long arrays normalized), `ParseUiStateJson`/`SerializeUiStateJson` round-trip + clamping + `palette="overseer"` + `scanlines=false`.
- **Hotkey:** `IsValidBinding` rules (bare modifier invalid, single letter invalid, `Win+T` valid, `F13` alone valid, unassigned valid), `VkCodeToKeyName` incl. OEM keys (`=`, `-`, `/`, `` ` ``), `ToChips`/`ToDisplayString`, JSON round-trip (both bare and wrapped), `FindInternalConflicts` (detects clashes, ignores unassigned and self).
- **JsonDoc & Module Settings Writer:** nested path get/set, unknown-key preservation, missing/malformed skeleton creation, wrapped vs bare hotkey/int/bool round-trip, `BuildRunnerPowertoysIpcJson` and `BuildRunnerModuleStatusIpcJson` validity.
- Existing `SettingsModelTests` updated for `16` / `14`.
- **PanelLayout:** column count, balance, order, and no heading alone at the end of a column.
- **ResetModuleShortcutsInJson:** every row back to its default, all other settings kept.

## Verification (Worker)
Build ONLY `SettingsUI.vcxproj` and `SettingsUI.UnitTests.vcxproj` in `x64 Debug`:
```powershell
. .\tools\build\build-common.ps1; Ensure-VsDevEnvironment | Out-Null
msbuild.exe src\settings-ui\SettingsUI\SettingsUI.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nr:false /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
msbuild.exe src\settings-ui\SettingsUI.UnitTests\SettingsUI.UnitTests.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nr:false /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
& "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\TestWindow\vstest.console.exe" "E:\Depot\TailoredPowerToys\artifacts\bin\x64\Debug\tests\SettingsUI\SettingsUI.UnitTests.dll" /Platform:x64
```
Confirm exit `0`, `0` warnings, `0` errors, 100% test pass. Report exact created/modified files and test counts.
