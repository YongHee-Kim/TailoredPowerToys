# Spec: Native C++ Power Display Engine & Unit Tests (`T4.1`)

## Scope & Constraints
- **Allowed directories:**
  - `src/modules/powerdisplay/PowerDisplayLib/`
  - `src/modules/powerdisplay/PowerDisplay.UnitTests/`
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `docs/`, `src/common/`, `src/runner/`, `PowerDisplayModuleInterface/`, `PowerDisplay/`, or other modules.
- **Target OS & Arch:** Windows 11 only (`10.0.22000.0` min, `10.0.26100.0` SDK), `x64` and `ARM64` only. No `Win32` configs, no Win10 shims, no x86/x64-only intrinsics/asm, clean 64-bit casts (`uintptr_t`/`INT_PTR`/`LONG_PTR`).
- **Pure native C++23 (`stdcpplatest`, `/W4 /WX`).** Zero C#, zero .NET, zero ATL, zero new third-party dependencies.

## Projects & GUIDs

### 1. `src/modules/powerdisplay/PowerDisplayLib/PowerDisplayLib.vcxproj`
- GUID: `{88192a3b-4c5d-46e7-8901-abcdef012345}`
- `ConfigurationType`: `StaticLibrary`, `TargetName`: `PowerDisplayLib`
- `OutDir`: `$(RepoRoot)$(Platform)\$(Configuration)\`
- `x64` and `ARM64` only (inherits `Cpp.Build.props` / `v145`).
- References: `logger.vcxproj` (`{d9b8fc84-322a-4f9f-bbb9-20915c47ddfd}`), `SettingsAPI.vcxproj` (`{6955446d-23f7-4023-9bb3-8657f904af99}`).
- Imports: `deps\spdlog.props`, `packages\Microsoft.Windows.CppWinRT.2.0.250303.1`, `packages\Microsoft.Windows.ImplementationLibrary.1.0.260126.7` (with `packages.config`).
- Note: Use `<PrecompiledHeader>NotUsing</PrecompiledHeader>` for pure-logic `.cpp` files (or all files in `PowerDisplayLib`) so both `PowerDisplay.vcxproj` and `PowerDisplay.UnitTests.vcxproj` consume headers and `.lib`/sources effortlessly!
- All public headers live under `src/modules/powerdisplay/PowerDisplayLib/`.

### 2. `src/modules/powerdisplay/PowerDisplay.UnitTests/PowerDisplay.UnitTests.vcxproj`
- GUID: `{992a3b4c-5d6e-47f8-9a01-bcdef0123456}`
- `NativeUnitTestProject` (follow `src/runner/UnitTests/UnitTests-Runner.vcxproj` style; mark `$(VCInstallDir)UnitTest\include` as `<ExternalIncludeDirectories>` + `<CAExcludePath>` to avoid external `C26466` inside `CppUnitTest.h`!).
- `OutDir`: `$(RepoRoot)$(Platform)\$(Configuration)\tests\PowerDisplay\`
- `TargetName`: `PowerDisplay.UnitTests`
- Compiles pure-logic `.cpp` files from `..\PowerDisplayLib\` directly (or links `PowerDisplayLib.lib` + `dxva2.lib;wbemuuid.lib;ole32.lib;oleaut32.lib;shlwapi.lib;user32.lib;gdi32.lib;advapi32.lib`). Linking `PowerDisplayLib.lib` (or compiling pure-logic + `MonitorManager` files cleanly) lets us run the live `DiscoverMonitors(false)` smoke test too!

## Module Design (`namespace PowerDisplayCore`)

### `DisplayModels.h`
```cpp
enum class MonitorBackend { Unknown = 0, DdcCi = 1, Wmi = 2 };

struct VcpFeatureState
{
    uint8_t code = 0;
    bool supported = false;
    uint32_t currentValue = 0;
    uint32_t maxValue = 100;
    std::vector<uint32_t> discreteValues;
};

struct MonitorState
{
    std::wstring id;               // Stable EDID/device-path ID (fallback: deviceName)
    std::wstring friendlyName;     // Friendly name from QueryDisplayConfig
    std::wstring deviceName;       // e.g. \\.\DISPLAY1
    int displayIndex = 0;          // 1-based user-facing index (#1, #2, ...)
    bool isPrimary = false;
    RECT monitorRect{};
    RECT workRect{};
    MonitorBackend backend = MonitorBackend::Unknown;
    std::wstring capabilitiesString;
    VcpFeatureState brightness{ 0x10 };
    VcpFeatureState contrast{ 0x12 };
    VcpFeatureState volume{ 0x62 };
    VcpFeatureState colorPreset{ 0x14 };
    VcpFeatureState inputSource{ 0x60 };
    VcpFeatureState powerMode{ 0xD6 };
    std::vector<uint8_t> supportedVcpCodes;
};
```

### `VcpCodes.h` / `VcpCodes.cpp`
- Constants: `kVcpBrightness = 0x10`, `kVcpContrast = 0x12`, `kVcpColorPreset = 0x14`, `kVcpInputSource = 0x60`, `kVcpVolume = 0x62`, `kVcpPowerMode = 0xD6`.
- `GetVcpCodeName(uint8_t code)` (MCCS v2.2a names for standard codes).
- `GetVcpValueName(uint8_t code, uint32_t value)`:
  - `0x14` Color Preset: `0x01` sRGB, `0x02` Native, `0x04` 5000K, `0x05` 6500K, `0x06` 7500K, `0x08` 9300K, `0x0B` User 1, `0x0C` User 2, `0x0D` User 3.
  - `0x60` Input Source: `0x01` VGA-1, `0x03` DVI-1, `0x0F` DisplayPort-1, `0x10` DisplayPort-2, `0x11` HDMI-1, `0x12` HDMI-2, `0x13` HDMI-3, `0x1B` USB-C.
  - `0xD6` Power Mode: `0x01` On, `0x04` Standby, `0x05` Off.
  - Fallback: formatted hex (e.g. `L"0x1A"`).
- `NormalizeToPercent(uint32_t value, uint32_t maxValue)` (safe `maxValue == 0`, clamps `[0, 100]`, rounds).
- `ScaleFromPercent(int percent, uint32_t maxValue)` (clamps `[0, 100]`, rounds).

### `MccsCapabilitiesParser.h` / `MccsCapabilitiesParser.cpp`
- Pure C++23 parser for MCCS capability strings, e.g. `(prot(monitor)type(lcd)vcp(10 12 14(01 04 05 08 0B) 60(0F 11 12) 62 D6(01 04 05))mswhql(1))`.
- Case-insensitive `vcp(` lookup, handles nested parentheses cleanly, parses hex codes and optional per-code discrete hex value lists, deduplicates preserving order, handles empty/truncated/malformed strings without throwing.
- Returns `struct ParsedCapabilities { std::vector<uint8_t> codes; std::map<uint8_t, std::vector<uint32_t>> discreteValues; bool Supports(uint8_t code) const; };`.

### `LinkedBrightness.h` / `LinkedBrightness.cpp`
- `PlanLinkedBrightness(const std::vector<MonitorState>& monitors, const std::vector<std::wstring>& excludedIds, const std::wstring& sourceId, int newSourcePercent)`:
  - Computes delta from source monitor's current brightness percent and applies delta to all other controllable (`backend != Unknown && brightness.supported`), non-excluded monitors, clamping each result to `[0, 100]`.
  - Returns `std::vector<std::pair<std::wstring, int>>` (`monitorId`, `targetPercent`).
- `class WheelDeltaAccumulator`: accumulates signed Windows `WHEEL_DELTA` (120) notches and emits integer step counts (`increment` clamped `[1, 25]`).

### `PowerDisplaySettings.h` / `PowerDisplaySettings.cpp`
- Pure C++23 strict RFC-8259 JSON parser/serializer (no WinRT/COM apartment dependency!) + atomic file I/O (`.tmp` + `FlushFileBuffers` + `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`).
- `%LOCALAPPDATA%\Microsoft\PowerToys\PowerDisplay\settings.json`:
  - `struct HotkeyConfig { bool win = true; bool ctrl = true; bool alt = false; bool shift = true; uint32_t code = 0x50; std::wstring key = L"P"; };`
  - `struct PowerDisplaySettings`:
    - `HotkeyConfig activationShortcut;` (default `Win+Ctrl+Shift+P`)
    - `int monitorRefreshDelay = 5;` (clamped `[1, 30]`)
    - `int mouseWheelIncrement = 5;` (clamped `[1, 25]`)
    - `int mouseWheelControlMode = 0;` (`0 = Disabled`, `1 = All`, `2 = Primary`, `3 = CursorMonitor`)
    - `bool restoreSettingsOnStartup = false;`
    - `bool maxCompatibilityMode = false;`
    - `bool showSystemTrayIcon = true;`
    - `bool showProfileSwitcher = true;`
    - `bool showIdentifyMonitorsButton = true;`
    - `bool linkedLevelsActive = false;`
    - `std::vector<std::wstring> excludedFromSyncMonitorIds;`
  - Preserves ALL unrelated keys inside `"properties"` and top-level object when saving back!
- `%LOCALAPPDATA%\Microsoft\PowerToys\PowerDisplay\profiles.json`:
  - `struct ProfileMonitorSetting { std::wstring monitorId; std::optional<int> brightness; std::optional<int> contrast; std::optional<int> volume; std::optional<int> colorTemperatureVcp; };`
  - `struct PowerDisplayProfile { std::wstring name; int id = 0; std::vector<ProfileMonitorSetting> monitorSettings; std::wstring createdDate; std::wstring lastModified; bool IsValid() const; };`
  - Parse/serialize JSON array or `{"profiles": [...]}` cleanly (accept both on read; serialize canonical JSON array or matching upstream `{"profiles": [...]}` — note: wrap cleanly as `{"profiles": [...]}` and handle raw `[...]` on read!).
  - Helpers for `GetPowerDisplaySettingsPath()` and `GetPowerDisplayProfilesPath()`.

### `DdcController.h` / `DdcController.cpp`
- Uses Win32 `dxva2.lib` (`GetNumberOfPhysicalMonitorsFromHMONITOR`, `GetPhysicalMonitorsFromHMONITOR`, `DestroyPhysicalMonitors` via RAII, `GetCapabilitiesStringLength`, `CapabilitiesRequestAndCapabilitiesReply`, `GetVCPFeatureAndVCPFeatureReply`, `SetVCPFeature`).
- Reads capabilities string -> `MccsCapabilitiesParser`.
- If `maxCompatibilityMode == true` and capabilities string is empty/unparseable, probes `0x10`, `0x12`, `0x14`, `0x60`, `0x62` via `GetVCPFeatureAndVCPFeatureReply`.
- Retries `GetVCPFeatureAndVCPFeatureReply` / `SetVCPFeature` up to 2 times with 20 ms backoff on transient DDC/CI failure.
- Never crashes or throws when a monitor does not support DDC/CI (e.g., virtual display, RDP, internal panel).

### `WmiController.h` / `WmiController.cpp`
- Uses COM `ROOT\WMI` (`wbemuuid.lib`, `ole32.lib`, `oleaut32.lib`):
  - Initializes COM safely (handles `RPC_E_CHANGED_MODE` gracefully, restores only if we initialized).
  - Queries `WmiMonitorBrightness` (`InstanceName`, `CurrentBrightness`) and invokes `WmiMonitorBrightnessMethods::WmiSetBrightness(Timeout=0, Brightness=level)`.
  - Fails gracefully (returns `std::nullopt` / `false`) on desktops without an internal WMI backlight panel.

### `MonitorManager.h` / `MonitorManager.cpp`
- Discovers active monitors via `EnumDisplayMonitors` + `GetMonitorInfoW(MONITORINFOEXW)` + `QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS)` + `DisplayConfigGetDeviceInfo` (`DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME` for friendly name + `monitorDevicePath`, `outputTechnology` to identify internal panels).
- Associates WMI brightness with internal panels when present; associates DDC/CI physical monitors with external (or fallback) panels.
- Thread-safe mutex-protected state cache:
  - `std::vector<MonitorState> DiscoverMonitors(bool maxCompatibilityMode);`
  - `bool SetBrightness(const std::wstring& monitorId, int percent);`
  - `bool SetContrast(const std::wstring& monitorId, int percent);`
  - `bool SetVolume(const std::wstring& monitorId, int percent);`
  - `bool SetVcpRaw(const std::wstring& monitorId, uint8_t vcpCode, uint32_t rawValue);`
  - `void ApplyProfile(const PowerDisplayProfile& profile);`
  - `std::vector<MonitorState> GetCachedMonitors() const;`

## Unit Tests (`PowerDisplay.UnitTests`)
1. `MccsCapabilitiesParser`: full MCCS string with nested parens, lowercase hex, duplicate codes, empty/truncated/corrupt strings.
2. `VcpCodes`: code names, preset/input/power value names, hex fallback, `NormalizeToPercent` / `ScaleFromPercent` rounding/clamping/`max=0`.
3. `LinkedBrightness` & `WheelDeltaAccumulator`: delta propagation, clamping `[0, 100]`, exclusion list, skipping uncontrollable monitors, signed wheel accumulation with custom increment.
4. `PowerDisplaySettings`: missing/empty/malformed JSON defaults, full round-trip, clamping bounds, preserving unrelated keys, BOM handling, atomic file write/read round-trip.
5. `PowerDisplayProfile`: `IsValid()`, serialize/parse round-trip (both `{"profiles":[...]}` and bare `[...]`), optional null fields, malformed skipping.
6. `MonitorManager::DiscoverMonitors(false)` smoke test: completes cleanly without throwing/crashing on this machine (whether 0, 1, or N DDC/WMI monitors are attached).

## Verification (Worker)
Compile ONLY your 2 assigned `.vcxproj` files:
```powershell
. .\tools\build\build-common.ps1; Ensure-VsDevEnvironment | Out-Null
$opts = '/p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true /p:SolutionDir=E:\Depot\TailoredPowerToys\ /m:1 /nr:false /nologo /clp:Summary;ErrorsOnly;WarningsOnly'
msbuild.exe src\modules\powerdisplay\PowerDisplayLib\PowerDisplayLib.vcxproj ($opts -split ' ')
msbuild.exe src\modules\powerdisplay\PowerDisplay.UnitTests\PowerDisplay.UnitTests.vcxproj ($opts -split ' ')
```
Run `vstest.console.exe` on `x64\Debug\tests\PowerDisplay\PowerDisplay.UnitTests.dll` (100% pass required!).
Report exact created files, build results (0 errors/0 warnings), test counts, outputs verified (`PowerDisplayLib.lib`, `PowerDisplay.UnitTests.dll`), and project GUIDs.
