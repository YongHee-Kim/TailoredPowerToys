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

    // Converts normalized float PCM [-1, 1] to clamped signed 16-bit PCM.
    std::vector<int16_t> FloatToPcm16(const std::vector<float>& monoPcm);
}
