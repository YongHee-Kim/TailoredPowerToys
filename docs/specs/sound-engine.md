# Worker Spec: Shared Native Sound Engine (`T12.1`)

## 1. Objective & Scope
Implement the reusable pure-C++23 synthesized sound library under **`src/common/Sound/`** and its native unit test suite under **`src/common/Sound/Sound.UnitTests/`**.

This library has **zero audio asset files**, **zero third-party dependencies**, and **zero ATL/C#/.NET dependencies**. Both `DisplayToggle` (`T12.2b`) and `SettingsUI` v2 (`TS.8`) will consume it.

- **Allowed edits:** `src/common/Sound/**` ONLY.
- **Forbidden:** Do NOT edit `PowerToys.slnx`, `TASKBOARD.md`, `src/settings-ui/`, `src/modules/`, `src/runner/`, or inspect `main` / git history.
- **Platform policy:** Windows 11 only (`10.0.22000.0` min, `10.0.26100.0` SDK), `x64` and `ARM64` only (NO `Win32` configs), C++23, `/W4 /WX`, ARM64-clean (no x86/x64 intrinsics).

## 2. Project Layout & MSBuild Settings
Create:
- `src/common/Sound/Sound.vcxproj` (StaticLibrary, `TargetName = Sound`, `OutDir = $(RepoRoot)$(Platform)\$(Configuration)\`, `IntDir = $(Platform)\$(Configuration)\Sound\`, `<AdditionalOptions>/FS %(AdditionalOptions)</AdditionalOptions>` to avoid MSVC 14.51 `C2471` PDB collisions under `/MP`).
  - Include dirs: `$(MSBuildThisFileDirectory);$(RepoRoot)src\common\inc;$(RepoRoot)src\;`
  - ProjectReferences: `..\logger\logger.vcxproj` (`{d9b8fc84-322a-4f9f-bbb9-20915c47ddfd}`) — use `<AdditionalDependencies>` only on consumers, not static lib.
  - ProjectGuid: `{a8c2d910-4b3e-4f1a-9d6c-123456789a01}` (unique).
  - Source files: `SoundSynth.h`, `SoundSynth.cpp`, `SoundPlayer.h`, `SoundPlayer.cpp`, `packages.config` (only if WIL/CppWinRT needed — better: use pure Win32/COM `<wrl/client.h>` or minimal RAII + `<xaudio2.h>` directly with zero extra NuGet packages!).
  - Wait: check if `src/common/logger/logger.h` requires `spdlog.props` or `packages.config` — if you want zero NuGet coupling in `Sound.vcxproj`, import `..\..\..\deps\spdlog.props` or use lightweight `OutputDebugStringW` fallback? Actually **matching `PowerDisplayLib.vcxproj` is cleanest**: check `src/common/logger/logger.vcxproj` & `src/modules/powerdisplay/PowerDisplayLib/PowerDisplayLib.vcxproj` for the exact `deps\spdlog.props` + `packages.config` setup already restored in `packages/`.
- `src/common/Sound/Sound.UnitTests/Sound.UnitTests.vcxproj` (DynamicLibrary, `TargetName = Sound.UnitTests`, `OutDir = $(RepoRoot)$(Platform)\$(Configuration)\tests\Sound\`, `IntDir = $(Platform)\$(Configuration)\Sound.UnitTests\`, `UnitTestProjectType = NativeUnitTest`).
  - Copy the exact `CppUnitTest.h` Code Analysis suppression pattern from `src/modules/powerdisplay/PowerDisplay.UnitTests/PowerDisplay.UnitTests.vcxproj` (`ExternalIncludeDirectories`, `CAExcludePath`, disable warning `26466`).
  - Link `$(RepoRoot)$(Platform)\$(Configuration)\Sound.lib` and `xaudio2.lib` (and `ole32.lib`), plus `logger.lib` if `Sound.lib` calls `Logger`.
  - ProjectGuid: `{a8c2d910-4b3e-4f1a-9d6c-123456789a02}` (unique).
  - Source files: `SoundUnitTests.cpp`.

## 3. Exact Public API (`namespace PowerToys::Sound`)

### 3.1 `SoundSynth.h` / `SoundSynth.cpp` (100% pure C++23 — NO `<xaudio2.h>`, NO `<Windows.h>` required)

```cpp
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace PowerToys::Sound
{
    inline constexpr uint32_t kDefaultSampleRate = 48000;
    inline constexpr size_t kMaxVoicesPerRecipe = 4;

    // Equal temperament (A4 = 440.0 Hz). Accepts scientific pitch "C0".."B8"
    // with optional '#' or 'b' accidental (e.g. "C4", "Bb2", "F#5", "G4").
    // Returns std::nullopt on invalid syntax or out-of-range octave.
    std::optional<float> NoteToHz(std::string_view note) noexcept;
    float MidiToHz(int midiNote) noexcept;

    struct ChimeNote
    {
        float startSec = 0.0f;
        float durationSec = 0.30f;
        float freqHz = 440.0f;
    };

    struct ChimeRecipe
    {
        std::vector<ChimeNote> notes;
        float targetPeak = 0.55f;   // clamped to [0.0, 1.0]
        float attackSec = 0.006f;   // linear fade-in
        float decayFactor = 0.28f;  // exp(-t / (dur * decayFactor))
        float tailFadeSec = 0.012f; // linear tail fade-out (min 2 ms)
    };

    // Warm additive-sine electric-piano/bell synthesizer (matches YongHee-Kim/DisplayToggle/src/sound.rs):
    //   tone(t) = 1.00 * sin(2pi*f*t)
    //           + 0.20 * sin(4pi*f*t) * exp(-7.5 * t)
    //           + 0.06 * sin(6pi*f*t) * exp(-13.0 * t)
    // Guarantees edge fades >= 2 ms and peak <= targetPeak <= 1.0.
    std::vector<float> RenderChime(const ChimeRecipe& recipe, uint32_t sampleRate = kDefaultSampleRate);

    enum class Waveform : uint8_t
    {
        Sine,
        Square,
        Triangle,
        Saw,
        Noise
    };

    struct VoiceRecipe
    {
        Waveform waveform = Waveform::Sine;
        float startSec = 0.0f;
        float durationSec = 0.10f;
        float startHz = 440.0f;
        float endHz = 440.0f;
        bool expSweep = false;
        float pulseWidth = 0.5f;     // for Square (clamped 0.05..0.95)
        float gain = 1.0f;

        // ADSR envelope (seconds; sustainLevel in 0..1)
        float attackSec = 0.002f;
        float decaySec = 0.020f;
        float sustainLevel = 0.7f;
        float releaseSec = 0.010f;

        uint32_t noiseSeed = 0x54505431u; // deterministic xorshift32

        // Optional effects (0 / <=0 disables each)
        float lowPassHz = 0.0f;      // one-pole low-pass cutoff
        float highPassHz = 0.0f;     // one-pole high-pass cutoff
        int bitDepth = 0;            // 2..16 for lo-fi bit-crush
        int sampleRateHold = 0;      // >=2 holds every Nth sample
        float tremoloHz = 0.0f;
        float tremoloDepth = 0.0f;   // 0..1
        float echoDelayMs = 0.0f;
        float echoFeedback = 0.0f;   // clamped 0..0.7
    };

    struct SoundRecipe
    {
        std::vector<VoiceRecipe> voices; // up to kMaxVoicesPerRecipe (extra ignored safely)
        float targetPeak = 0.60f;        // clamped to [0.0, 1.0]
        bool removeDcOffset = true;
    };

    // Deterministic layered synthesizer. Mandatory >= 2 ms fade-in/out on final buffer
    // and peak clamp <= 1.0 so sounds never click or clip.
    std::vector<float> RenderRecipe(const SoundRecipe& recipe, uint32_t sampleRate = kDefaultSampleRate);

    enum class SoundId : uint8_t
    {
        DisplayToggleSecond,
        DisplayTogglePc,
        DisplayToggleExtend,
        DisplayToggleDuplicate,
        DisplayToggleFailure,

        UiTileOn,
        UiTileOff,
        UiHoverTick,
        UiMenuOpen,
        UiDragPickup,
        UiDropSwap,
        UiCaptureStart,
        UiCaptureSaved,
        UiCancel,
        UiError,
        UiBootSplash
    };

    // Renders the exact preset registered in docs/specs/sound-effects.md.
    std::vector<float> RenderPreset(SoundId id, uint32_t sampleRate = kDefaultSampleRate);
    std::vector<float> RenderPreset(SoundId id, double& outDurationSec); // optional helper not required

    // Converts normalized float PCM [-1, 1] to clamped signed 16-bit PCM.
    std::vector<int16_t> FloatToPcm16(const std::vector<float>& monoPcm);
}
```

Wait: avoid the extra `RenderPreset` overload (`outDurationSec`) so the API stays minimal and unambiguous — keep just `std::vector<float> RenderPreset(SoundId id, uint32_t sampleRate = kDefaultSampleRate);`.

Exact **Display Toggle** preset recipes (must match `docs/specs/sound-effects.md` & `YongHee-Kim/DisplayToggle/src/sound.rs`):
- `DisplayToggleSecond`: `{0.00f, 0.38f, 261.63f}`, `{0.11f, 0.56f, 392.00f}` (`670 ms`, `targetPeak=0.55f`)
- `DisplayTogglePc`: `{0.00f, 0.38f, 392.00f}`, `{0.11f, 0.56f, 261.63f}` (`670 ms`, `targetPeak=0.55f`)
- `DisplayToggleExtend`: `{0.00f, 0.30f, 261.63f}`, `{0.09f, 0.30f, 329.63f}`, `{0.18f, 0.56f, 392.00f}` (`740 ms`, `targetPeak=0.55f`)
- `DisplayToggleDuplicate`: `{0.00f, 0.38f, 261.63f}`, `{0.11f, 0.56f, 523.25f}` (`670 ms`, `targetPeak=0.55f`)
- `DisplayToggleFailure`: `{0.00f, 0.20f, 116.54f}`, `{0.00f, 0.20f, 164.81f}`, `{0.24f, 0.30f, 116.54f}`, `{0.24f, 0.30f, 164.81f}` (`540 ms`, `targetPeak=0.55f`)

Exact **Settings GUI v2** preset recipes (match `docs/specs/sound-effects.md`):
- `UiTileOn` (`100 ms`): 8 ms noise click + `440→880 Hz` square sweep (`bitDepth=6`, `sampleRateHold=3`)
- `UiTileOff` (`120 ms`): 8 ms noise click + `659.25→220 Hz` low-passed square sweep (`lowPassHz=1200`)
- `UiHoverTick` (`12 ms`): `1975.53 Hz` sine, `targetPeak=0.14f`
- `UiMenuOpen` (`50 ms`): `40 ms` high-passed noise swish (`highPassHz=900`) + `1174.66 Hz` triangle chirp
- `UiDragPickup` (`60 ms`): `123.47 Hz` sine thunk + `6 ms` noise click
- `UiDropSwap` (`70 ms`): two `10 ms` filtered noise relay clicks at `0 ms` and `30 ms`
- `UiCaptureStart` (`180 ms`): three `50 ms` square beeps at `0/60/120 ms` (`523.25 / 659.25 / 783.99 Hz`)
- `UiCaptureSaved` (`160 ms`): two-note major-third triangle chime (`523.25 Hz` @ `0 ms` `100 ms`, `659.25 Hz` @ `60 ms` `100 ms`)
- `UiCancel` (`80 ms`): `392.00→293.66 Hz` low-passed descending square
- `UiError` (`250 ms`): `110.00 Hz` square buzz with `24 Hz` tremolo (`tremoloDepth=0.65f`)
- `UiBootSplash` (`600 ms`): `61.74 Hz` soft sine hum swell (`lowPassHz=220`) + soft seeded ticks

### 3.2 `SoundPlayer.h` / `SoundPlayer.cpp` (Win32 XAudio2, `xaudio2.lib`)
```cpp
#pragma once

#include "SoundSynth.h"
#include <cstdint>
#include <span>

namespace PowerToys::Sound
{
    class SoundPlayer
    {
    public:
        SoundPlayer();
        ~SoundPlayer() noexcept;

        SoundPlayer(const SoundPlayer&) = delete;
        SoundPlayer& operator=(const SoundPlayer&) = delete;

        // Initializes XAudio2 lazily or eagerly. Returns false cleanly (logs once, never throws)
        // when no audio device exists or COM/XAudio2 creation fails.
        bool Initialize() noexcept;
        void Shutdown() noexcept;

        // Thread-safe. Starts engine if stopped, steals oldest active voice if all 4 are busy.
        void Play(std::span<const float> monoPcm, uint32_t sampleRate = kDefaultSampleRate) noexcept;
        void PlayPreset(SoundId id) noexcept;

        void SetMuted(bool muted) noexcept;
        bool IsMuted() const noexcept;

        void SetVolume(float volume01) noexcept; // clamped 0.0..1.0
        float GetVolume() const noexcept;

        // Waits up to timeoutMs for all active voices to drain (useful before short-lived exe exits).
        void WaitUntilDrained(uint32_t timeoutMs = 1500) noexcept;

        bool IsEngineRunning() const noexcept;
        bool IsAvailable() const noexcept;

    private:
        struct Impl;
        Impl* m_impl = nullptr;
    };
}
```
Implementation requirements:
- Use `#include <xaudio2.h>` and `#pragma comment(lib, "xaudio2.lib")` + `#pragma comment(lib, "ole32.lib")`.
- Pre-allocate a pool of **4** `IXAudio2SourceVoice*` voices configured for mono `WAVE_FORMAT_IEEE_FLOAT` at `kDefaultSampleRate` (48 kHz). Note: `SubmitSourceBuffer` requires the PCM buffer to stay alive while playing — keep an owned `std::vector<float>` slot per voice (and do **not** free/overwrite it until `Stop()`+`FlushSourceBuffers()` or buffer end)!
- Cache rendered presets in `Impl` on first `PlayPreset` call.
- **Idle CPU ≈ 0%:** Dedicated lightweight watchdog thread wakes via `std::condition_variable::wait_for` (NO busy loop, wakes only when playing or once after `2000 ms` of silence), checks whether all 4 voices have `BuffersQueued == 0`, and calls `IXAudio2::StopEngine()` once silent for `2000 ms`. Calling `Play()` calls `StartEngine()` transparently if stopped.
- Device-loss recovery: if `StartEngine()` or `SubmitSourceBuffer()` returns `XAUDIO2_E_DEVICE_INVALIDATED` (or `AUDCLNT_E_DEVICE_INVALIDATED`), tear down XAudio2, attempt re-init once, and if still unavailable degrade silently without throwing.
- `CoInitializeEx(nullptr, COINIT_MULTITHREADED)` safely handled (treat `RPC_E_CHANGED_MODE` as usable without calling `CoUninitialize()`).
- Log initialization failures once (do not spam logs on every `Play()`).
- `WaitUntilDrained(timeoutMs)` polls voice `BuffersQueued` in `15 ms` sleeps up to `timeoutMs` (returns immediately if muted, unavailable, or already drained).

## 4. Required Unit Tests (`src/common/Sound/Sound.UnitTests/SoundUnitTests.cpp`)
1. `NoteToHzParsesNaturalSharpsFlatsAndRejectsInvalid` (`A4 == 440`, `C4 ~= 261.63`, `E4 ~= 329.63`, `G4 ~= 392.00`, `C5 ~= 523.25`, `Bb2 ~= 116.54`, `E3 ~= 164.81`, `F#4 == Gb4`, rejects `""`, `"H4"`, `"C9"`, `"C-1"`, `"C##4"`).
2. `MidiToHzMatchesStandardTuning`.
3. `RenderChimeProducesExpectedLengthPeakAndEdgeFades` (check `DisplayToggleSecond` `670 ms` = `32160` samples @ 48 kHz, `DisplayToggleExtend` `740 ms`, peak within `[0.50, 0.56]`, first & last 48 samples fade to ~0).
4. `RenderRecipeIsDeterministicWithSeededNoise` (two calls produce bit-identical `std::vector<float>`).
5. `AllPresetsRenderCleanlyWithoutClippingDcOrClicks`: iterate ALL 16 `SoundId` values:
   - Non-empty, matches expected duration (tolerance `±2 ms`),
   - Max `|sample| <= 1.0f`,
   - First sample and last sample `|s| < 0.05f`,
   - `|mean(samples)| < 0.02f` (low DC offset),
   - No `NaN` or `Inf`.
6. `FloatToPcm16ClampsOutOfRangeSamples`.
7. `SoundPlayerLifecycleIsSafeWithOrWithoutAudioDevice` (`Initialize`, `SetMuted`, `SetVolume` clamping, `PlayPreset`, `WaitUntilDrained(250)`, `Shutdown`).

## 5. Worker Verification Command
Compile BOTH projects cleanly in `x64 Debug` (do not run full solution build):
```powershell
& (Get-Command msbuild -ErrorAction SilentlyContinue ?? "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\amd64\MSBuild.exe") `
  "E:\Depot\TailoredPowerToys\src\common\Sound\Sound.vcxproj" /p:Configuration=Debug /p:Platform=x64 /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true "/p:SolutionDir=E:\Depot\TailoredPowerToys\" /m:1 /nr:false
```
(Note: if `Sound.vcxproj` needs `logger.lib`, link `$(RepoRoot)$(Platform)\$(Configuration)\logger.lib` only in `Sound.UnitTests.vcxproj`.)
Then compile `Sound.UnitTests.vcxproj` with the same flags and report exact exit codes and files created.
