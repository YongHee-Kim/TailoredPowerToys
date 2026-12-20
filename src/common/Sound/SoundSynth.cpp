#include "SoundSynth.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>

namespace PowerToys::Sound
{
    namespace
    {
        constexpr double kTwoPi = 2.0 * std::numbers::pi_v<double>;
        constexpr double kMinEdgeFadeSec = 0.002;
        constexpr uint32_t kDefaultNoiseSeed = 0x54505431u;

        uint32_t NextXorshift32(uint32_t& state) noexcept
        {
            uint32_t x = state;
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            state = x;
            return x;
        }

        void ApplyEdgeFades(std::vector<float>& buffer, uint32_t sampleRate, double fadeInSec, double fadeOutSec) noexcept
        {
            const size_t n = buffer.size();
            if (n == 0 || sampleRate == 0)
            {
                return;
            }

            if (n == 1)
            {
                buffer[0] = 0.0f;
                return;
            }

            const size_t half = n / 2;
            const size_t minFadeSamples = std::max<size_t>(1, static_cast<size_t>(std::ceil(static_cast<double>(sampleRate) * kMinEdgeFadeSec)));
            const size_t fadeInSamples = std::min(half, std::max(minFadeSamples, static_cast<size_t>(std::llround(std::max(0.0, fadeInSec) * sampleRate))));
            const size_t fadeOutSamples = std::min(half, std::max(minFadeSamples, static_cast<size_t>(std::llround(std::max(0.0, fadeOutSec) * sampleRate))));

            for (size_t i = 0; i < fadeInSamples; ++i)
            {
                const double gain = static_cast<double>(i) / static_cast<double>(fadeInSamples);
                buffer[i] = static_cast<float>(static_cast<double>(buffer[i]) * gain);
            }

            for (size_t i = 0; i < fadeOutSamples; ++i)
            {
                const double gain = static_cast<double>(i) / static_cast<double>(fadeOutSamples);
                buffer[n - 1 - i] = static_cast<float>(static_cast<double>(buffer[n - 1 - i]) * gain);
            }
        }

        void NormalizeAndClamp(std::vector<float>& buffer, float rawTargetPeak) noexcept
        {
            const float targetPeak = std::isfinite(rawTargetPeak) ? std::clamp(rawTargetPeak, 0.0f, 1.0f) : 0.0f;
            float maxAbs = 0.0f;

            for (float& sample : buffer)
            {
                if (!std::isfinite(sample))
                {
                    sample = 0.0f;
                }
                const float absVal = std::fabs(sample);
                if (absVal > maxAbs)
                {
                    maxAbs = absVal;
                }
            }

            if (targetPeak <= 0.0f || maxAbs <= 1e-9f)
            {
                std::fill(buffer.begin(), buffer.end(), 0.0f);
                return;
            }

            const float scale = targetPeak / maxAbs;
            for (float& sample : buffer)
            {
                sample = std::clamp(sample * scale, -1.0f, 1.0f);
            }
        }

        double SampleWaveform(Waveform waveform, double phase, double pulseWidth, uint32_t& rngState) noexcept
        {
            switch (waveform)
            {
            case Waveform::Sine:
                return std::sin(kTwoPi * phase);
            case Waveform::Square:
                return (phase < pulseWidth) ? 1.0 : -1.0;
            case Waveform::Triangle:
                if (phase < 0.25)
                {
                    return 4.0 * phase;
                }
                if (phase < 0.75)
                {
                    return 2.0 - 4.0 * phase;
                }
                return 4.0 * phase - 4.0;
            case Waveform::Saw:
                return 2.0 * phase - 1.0;
            case Waveform::Noise:
                return (static_cast<double>(NextXorshift32(rngState)) / 2147483647.5) - 1.0;
            default:
                return 0.0;
            }
        }

        size_t SecondsToSamples(double seconds, uint32_t sampleRate) noexcept
        {
            if (seconds <= 0.0 || sampleRate == 0)
            {
                return 0;
            }

            const long long rounded = std::llround(seconds * static_cast<double>(sampleRate));
            return (rounded > 0) ? static_cast<size_t>(rounded) : 0;
        }
    }

    float MidiToHz(int midiNote) noexcept
    {
        return static_cast<float>(440.0 * std::pow(2.0, (static_cast<double>(midiNote) - 69.0) / 12.0));
    }

    std::optional<float> NoteToHz(std::string_view note) noexcept
    {
        if (note.size() != 2 && note.size() != 3)
        {
            return std::nullopt;
        }

        int semitone = 0;
        switch (note[0])
        {
        case 'C':
            semitone = 0;
            break;
        case 'D':
            semitone = 2;
            break;
        case 'E':
            semitone = 4;
            break;
        case 'F':
            semitone = 5;
            break;
        case 'G':
            semitone = 7;
            break;
        case 'A':
            semitone = 9;
            break;
        case 'B':
            semitone = 11;
            break;
        default:
            return std::nullopt;
        }

        int accidental = 0;
        if (note.size() == 3)
        {
            if (note[1] == '#')
            {
                accidental = 1;
            }
            else if (note[1] == 'b')
            {
                accidental = -1;
            }
            else
            {
                return std::nullopt;
            }
        }

        const char octaveChar = note.back();
        if (octaveChar < '0' || octaveChar > '8')
        {
            return std::nullopt;
        }

        const int octave = static_cast<int>(octaveChar - '0');
        const int midiNote = (octave + 1) * 12 + semitone + accidental;
        return MidiToHz(midiNote);
    }

    std::vector<float> RenderChime(const ChimeRecipe& recipe, uint32_t sampleRate)
    {
        if (sampleRate == 0 || recipe.notes.empty())
        {
            return {};
        }

        double maxEndSec = 0.0;
        for (const ChimeNote& note : recipe.notes)
        {
            if (!std::isfinite(note.startSec) || !std::isfinite(note.durationSec) || note.durationSec <= 0.0f)
            {
                continue;
            }
            const double endSec = std::max(0.0, static_cast<double>(note.startSec)) + static_cast<double>(note.durationSec);
            if (endSec > maxEndSec)
            {
                maxEndSec = endSec;
            }
        }

        const size_t totalSamples = SecondsToSamples(maxEndSec, sampleRate);
        if (totalSamples == 0)
        {
            return {};
        }

        std::vector<float> buffer(totalSamples, 0.0f);
        const double attackSec = std::isfinite(recipe.attackSec) ? std::max(0.0, static_cast<double>(recipe.attackSec)) : 0.006;
        const double decayFactor = std::isfinite(recipe.decayFactor) ? std::max(1e-4, static_cast<double>(recipe.decayFactor)) : 0.28;
        const double tailFadeSec = std::isfinite(recipe.tailFadeSec)
            ? std::max(kMinEdgeFadeSec, static_cast<double>(recipe.tailFadeSec))
            : 0.012;
        const double sr = static_cast<double>(sampleRate);

        for (const ChimeNote& note : recipe.notes)
        {
            if (!std::isfinite(note.startSec) || !std::isfinite(note.durationSec) || !std::isfinite(note.freqHz) ||
                note.durationSec <= 0.0f || note.freqHz <= 0.0f)
            {
                continue;
            }

            const size_t startIdx = SecondsToSamples(std::max(0.0, static_cast<double>(note.startSec)), sampleRate);
            const size_t durSamples = SecondsToSamples(static_cast<double>(note.durationSec), sampleRate);
            if (startIdx >= totalSamples || durSamples == 0)
            {
                continue;
            }

            const size_t endIdx = std::min(totalSamples, startIdx + durSamples);
            const double noteDurSec = static_cast<double>(note.durationSec);
            const double decayTau = std::max(1e-5, noteDurSec * decayFactor);
            const double freq = static_cast<double>(note.freqHz);

            for (size_t i = 0; i < (endIdx - startIdx); ++i)
            {
                const double t = static_cast<double>(i) / sr;
                const double tone = std::sin(kTwoPi * freq * t) +
                                    0.20 * std::sin(2.0 * kTwoPi * freq * t) * std::exp(-7.5 * t) +
                                    0.06 * std::sin(3.0 * kTwoPi * freq * t) * std::exp(-13.0 * t);

                const double attackEnv = (attackSec > 0.0 && t < attackSec) ? (t / attackSec) : 1.0;
                const double decayEnv = std::exp(-t / decayTau);
                const double remaining = noteDurSec - t;
                const double tailEnv = (remaining < tailFadeSec) ? std::max(0.0, remaining / tailFadeSec) : 1.0;

                buffer[startIdx + i] += static_cast<float>(tone * attackEnv * decayEnv * tailEnv);
            }
        }

        ApplyEdgeFades(buffer, sampleRate, kMinEdgeFadeSec, kMinEdgeFadeSec);
        NormalizeAndClamp(buffer, recipe.targetPeak);
        return buffer;
    }

    std::vector<float> RenderRecipe(const SoundRecipe& recipe, uint32_t sampleRate)
    {
        if (sampleRate == 0 || recipe.voices.empty())
        {
            return {};
        }

        const size_t voiceCount = std::min(recipe.voices.size(), kMaxVoicesPerRecipe);
        double maxEndSec = 0.0;
        for (size_t vIdx = 0; vIdx < voiceCount; ++vIdx)
        {
            const VoiceRecipe& voice = recipe.voices[vIdx];
            if (!std::isfinite(voice.startSec) || !std::isfinite(voice.durationSec) || voice.durationSec <= 0.0f)
            {
                continue;
            }
            const double endSec = std::max(0.0, static_cast<double>(voice.startSec)) + static_cast<double>(voice.durationSec);
            if (endSec > maxEndSec)
            {
                maxEndSec = endSec;
            }
        }

        const size_t totalSamples = SecondsToSamples(maxEndSec, sampleRate);
        if (totalSamples == 0)
        {
            return {};
        }

        std::vector<float> mixBuffer(totalSamples, 0.0f);
        const double sr = static_cast<double>(sampleRate);
        const double dt = 1.0 / sr;

        for (size_t vIdx = 0; vIdx < voiceCount; ++vIdx)
        {
            const VoiceRecipe& voice = recipe.voices[vIdx];
            if (!std::isfinite(voice.startSec) || !std::isfinite(voice.durationSec) || !std::isfinite(voice.gain) ||
                voice.durationSec <= 0.0f || voice.gain == 0.0f)
            {
                continue;
            }

            const size_t startIdx = SecondsToSamples(std::max(0.0, static_cast<double>(voice.startSec)), sampleRate);
            const size_t durSamples = SecondsToSamples(static_cast<double>(voice.durationSec), sampleRate);
            if (startIdx >= totalSamples || durSamples == 0)
            {
                continue;
            }

            const size_t endIdx = std::min(totalSamples, startIdx + durSamples);
            const size_t voiceLen = endIdx - startIdx;
            std::vector<float> voiceBuf(voiceLen, 0.0f);

            const double startHz = std::isfinite(voice.startHz) ? std::max(0.0, static_cast<double>(voice.startHz)) : 0.0;
            const double endHz = std::isfinite(voice.endHz) ? std::max(0.0, static_cast<double>(voice.endHz)) : startHz;
            const bool useExpSweep = voice.expSweep && startHz > 0.0 && endHz > 0.0;
            const double pulseWidth = std::isfinite(voice.pulseWidth) ? std::clamp(static_cast<double>(voice.pulseWidth), 0.05, 0.95) : 0.5;
            const double voiceGain = static_cast<double>(voice.gain);

            const double attackSec = std::isfinite(voice.attackSec) ? std::max(0.0, static_cast<double>(voice.attackSec)) : 0.0;
            const double decaySec = std::isfinite(voice.decaySec) ? std::max(0.0, static_cast<double>(voice.decaySec)) : 0.0;
            const double sustainLevel = std::isfinite(voice.sustainLevel) ? std::clamp(static_cast<double>(voice.sustainLevel), 0.0, 1.0) : 0.7;
            const double releaseSec = std::isfinite(voice.releaseSec) ? std::max(0.0, static_cast<double>(voice.releaseSec)) : 0.0;
            const double actualDurSec = static_cast<double>(voiceLen) / sr;
            const double releaseStart = std::max(0.0, actualDurSec - releaseSec);

            const bool useLowPass = std::isfinite(voice.lowPassHz) && voice.lowPassHz > 0.0f;
            const double lpAlpha = useLowPass
                ? (dt / ((1.0 / (kTwoPi * std::min(static_cast<double>(voice.lowPassHz), 0.49 * sr))) + dt))
                : 0.0;
            double lpState = 0.0;

            const bool useHighPass = std::isfinite(voice.highPassHz) && voice.highPassHz > 0.0f;
            const double hpRc = useHighPass
                ? (1.0 / (kTwoPi * std::min(static_cast<double>(voice.highPassHz), 0.49 * sr)))
                : 0.0;
            const double hpAlpha = useHighPass ? (hpRc / (hpRc + dt)) : 0.0;
            double hpState = 0.0;
            double hpPrevIn = 0.0;

            const bool useBitCrush = voice.bitDepth >= 2 && voice.bitDepth <= 16;
            const double bitLevels = useBitCrush ? static_cast<double>(uint64_t{ 1 } << (static_cast<unsigned>(voice.bitDepth) - 1u)) : 0.0;

            const int holdPeriod = (voice.sampleRateHold >= 2) ? voice.sampleRateHold : 0;
            double heldSample = 0.0;

            const bool useTremolo = std::isfinite(voice.tremoloHz) && voice.tremoloHz > 0.0f &&
                                    std::isfinite(voice.tremoloDepth) && voice.tremoloDepth > 0.0f;
            const double tremoloHz = useTremolo ? static_cast<double>(voice.tremoloHz) : 0.0;
            const double tremoloDepth = useTremolo ? std::clamp(static_cast<double>(voice.tremoloDepth), 0.0, 1.0) : 0.0;

            uint32_t rngState = (voice.noiseSeed != 0u) ? voice.noiseSeed : kDefaultNoiseSeed;
            double phase = 0.0;

            for (size_t i = 0; i < voiceLen; ++i)
            {
                const double t = static_cast<double>(i) / sr;
                const double u = (voiceLen > 1) ? (static_cast<double>(i) / static_cast<double>(voiceLen - 1)) : 0.0;
                const double freq = useExpSweep ? (startHz * std::pow(endHz / startHz, u)) : (startHz + (endHz - startHz) * u);

                double sample = SampleWaveform(voice.waveform, phase, pulseWidth, rngState);
                phase += freq / sr;
                phase -= std::floor(phase);

                if (holdPeriod >= 2)
                {
                    if ((i % static_cast<size_t>(holdPeriod)) == 0)
                    {
                        heldSample = sample;
                    }
                    sample = heldSample;
                }

                if (useBitCrush)
                {
                    sample = std::clamp(std::round(sample * bitLevels) / bitLevels, -1.0, 1.0);
                }

                if (useLowPass)
                {
                    lpState += lpAlpha * (sample - lpState);
                    sample = lpState;
                }

                if (useHighPass)
                {
                    hpState = hpAlpha * (hpState + sample - hpPrevIn);
                    hpPrevIn = sample;
                    sample = hpState;
                }

                double env = sustainLevel;
                if (attackSec > 0.0 && t < attackSec)
                {
                    env = t / attackSec;
                }
                else if (decaySec > 0.0 && t < (attackSec + decaySec))
                {
                    const double decayProgress = (t - attackSec) / decaySec;
                    env = 1.0 - (1.0 - sustainLevel) * decayProgress;
                }

                if (releaseSec > 0.0 && t >= releaseStart)
                {
                    const double releaseGain = std::clamp((actualDurSec - t) / releaseSec, 0.0, 1.0);
                    env *= releaseGain;
                }

                if (useTremolo)
                {
                    const double lfo = 0.5 + 0.5 * std::sin(kTwoPi * tremoloHz * t);
                    env *= (1.0 - tremoloDepth) + tremoloDepth * lfo;
                }

                voiceBuf[i] = static_cast<float>(sample * env * voiceGain);
            }

            if (std::isfinite(voice.echoDelayMs) && voice.echoDelayMs > 0.0f &&
                std::isfinite(voice.echoFeedback) && voice.echoFeedback > 0.0f)
            {
                const size_t delaySamples = SecondsToSamples(static_cast<double>(voice.echoDelayMs) / 1000.0, sampleRate);
                const float feedback = std::clamp(voice.echoFeedback, 0.0f, 0.7f);
                if (delaySamples > 0 && delaySamples < voiceLen)
                {
                    for (size_t i = delaySamples; i < voiceLen; ++i)
                    {
                        voiceBuf[i] += feedback * voiceBuf[i - delaySamples];
                    }
                }
            }

            for (size_t i = 0; i < voiceLen; ++i)
            {
                mixBuffer[startIdx + i] += voiceBuf[i];
            }
        }

        if (recipe.removeDcOffset && !mixBuffer.empty())
        {
            double sum = 0.0;
            for (const float sample : mixBuffer)
            {
                sum += static_cast<double>(sample);
            }
            const float mean = static_cast<float>(sum / static_cast<double>(mixBuffer.size()));
            for (float& sample : mixBuffer)
            {
                sample -= mean;
            }
        }

        ApplyEdgeFades(mixBuffer, sampleRate, kMinEdgeFadeSec, kMinEdgeFadeSec);
        NormalizeAndClamp(mixBuffer, recipe.targetPeak);
        return mixBuffer;
    }

    std::vector<float> RenderPreset(SoundId id, uint32_t sampleRate)
    {
        switch (id)
        {
        case SoundId::DisplayToggleSecond:
            return RenderChime(
                ChimeRecipe{
                    .notes = {
                        { 0.00f, 0.38f, 261.63f },
                        { 0.11f, 0.56f, 392.00f },
                    },
                    .targetPeak = 0.55f,
                    .attackSec = 0.006f,
                    .decayFactor = 0.28f,
                    .tailFadeSec = 0.012f,
                },
                sampleRate);

        case SoundId::DisplayTogglePc:
            return RenderChime(
                ChimeRecipe{
                    .notes = {
                        { 0.00f, 0.38f, 392.00f },
                        { 0.11f, 0.56f, 261.63f },
                    },
                    .targetPeak = 0.55f,
                    .attackSec = 0.006f,
                    .decayFactor = 0.28f,
                    .tailFadeSec = 0.012f,
                },
                sampleRate);

        case SoundId::DisplayToggleExtend:
            return RenderChime(
                ChimeRecipe{
                    .notes = {
                        { 0.00f, 0.30f, 261.63f },
                        { 0.09f, 0.30f, 329.63f },
                        { 0.18f, 0.56f, 392.00f },
                    },
                    .targetPeak = 0.55f,
                    .attackSec = 0.006f,
                    .decayFactor = 0.28f,
                    .tailFadeSec = 0.012f,
                },
                sampleRate);

        case SoundId::DisplayToggleDuplicate:
            return RenderChime(
                ChimeRecipe{
                    .notes = {
                        { 0.00f, 0.38f, 261.63f },
                        { 0.11f, 0.56f, 523.25f },
                    },
                    .targetPeak = 0.55f,
                    .attackSec = 0.006f,
                    .decayFactor = 0.28f,
                    .tailFadeSec = 0.012f,
                },
                sampleRate);

        case SoundId::DisplayToggleFailure:
            return RenderChime(
                ChimeRecipe{
                    .notes = {
                        { 0.00f, 0.20f, 116.54f },
                        { 0.00f, 0.20f, 164.81f },
                        { 0.24f, 0.30f, 116.54f },
                        { 0.24f, 0.30f, 164.81f },
                    },
                    .targetPeak = 0.55f,
                    .attackSec = 0.006f,
                    .decayFactor = 0.28f,
                    .tailFadeSec = 0.012f,
                },
                sampleRate);

        case SoundId::UiTileOn:
            return RenderRecipe(
                SoundRecipe{
                    .voices = {
                        VoiceRecipe{
                            .waveform = Waveform::Noise,
                            .startSec = 0.000f,
                            .durationSec = 0.008f,
                            .gain = 0.80f,
                            .attackSec = 0.001f,
                            .decaySec = 0.004f,
                            .sustainLevel = 0.0f,
                            .releaseSec = 0.002f,
                            .noiseSeed = 0x54505401u,
                            .highPassHz = 1200.0f,
                        },
                        VoiceRecipe{
                            .waveform = Waveform::Square,
                            .startSec = 0.000f,
                            .durationSec = 0.100f,
                            .startHz = 440.00f,
                            .endHz = 880.00f,
                            .expSweep = true,
                            .gain = 0.70f,
                            .attackSec = 0.002f,
                            .decaySec = 0.025f,
                            .sustainLevel = 0.60f,
                            .releaseSec = 0.020f,
                            .bitDepth = 6,
                            .sampleRateHold = 3,
                        },
                    },
                    .targetPeak = 0.55f,
                    .removeDcOffset = true,
                },
                sampleRate);

        case SoundId::UiTileOff:
            return RenderRecipe(
                SoundRecipe{
                    .voices = {
                        VoiceRecipe{
                            .waveform = Waveform::Noise,
                            .startSec = 0.000f,
                            .durationSec = 0.008f,
                            .gain = 0.75f,
                            .attackSec = 0.001f,
                            .decaySec = 0.004f,
                            .sustainLevel = 0.0f,
                            .releaseSec = 0.002f,
                            .noiseSeed = 0x54505402u,
                            .lowPassHz = 2400.0f,
                        },
                        VoiceRecipe{
                            .waveform = Waveform::Square,
                            .startSec = 0.000f,
                            .durationSec = 0.120f,
                            .startHz = 659.25f,
                            .endHz = 220.00f,
                            .expSweep = true,
                            .gain = 0.75f,
                            .attackSec = 0.002f,
                            .decaySec = 0.030f,
                            .sustainLevel = 0.55f,
                            .releaseSec = 0.025f,
                            .lowPassHz = 1200.0f,
                        },
                    },
                    .targetPeak = 0.55f,
                    .removeDcOffset = true,
                },
                sampleRate);

        case SoundId::UiHoverTick:
            return RenderRecipe(
                SoundRecipe{
                    .voices = {
                        VoiceRecipe{
                            .waveform = Waveform::Sine,
                            .startSec = 0.000f,
                            .durationSec = 0.012f,
                            .startHz = 1975.53f,
                            .endHz = 1975.53f,
                            .gain = 1.0f,
                            .attackSec = 0.002f,
                            .decaySec = 0.006f,
                            .sustainLevel = 0.0f,
                            .releaseSec = 0.004f,
                        },
                    },
                    .targetPeak = 0.14f,
                    .removeDcOffset = true,
                },
                sampleRate);

        case SoundId::UiMenuOpen:
            return RenderRecipe(
                SoundRecipe{
                    .voices = {
                        VoiceRecipe{
                            .waveform = Waveform::Noise,
                            .startSec = 0.000f,
                            .durationSec = 0.040f,
                            .gain = 0.55f,
                            .attackSec = 0.004f,
                            .decaySec = 0.020f,
                            .sustainLevel = 0.20f,
                            .releaseSec = 0.016f,
                            .noiseSeed = 0x54505403u,
                            .highPassHz = 900.0f,
                        },
                        VoiceRecipe{
                            .waveform = Waveform::Triangle,
                            .startSec = 0.010f,
                            .durationSec = 0.040f,
                            .startHz = 1174.66f,
                            .endHz = 1174.66f,
                            .gain = 0.70f,
                            .attackSec = 0.002f,
                            .decaySec = 0.015f,
                            .sustainLevel = 0.30f,
                            .releaseSec = 0.015f,
                        },
                    },
                    .targetPeak = 0.40f,
                    .removeDcOffset = true,
                },
                sampleRate);

        case SoundId::UiDragPickup:
            return RenderRecipe(
                SoundRecipe{
                    .voices = {
                        VoiceRecipe{
                            .waveform = Waveform::Sine,
                            .startSec = 0.000f,
                            .durationSec = 0.060f,
                            .startHz = 123.47f,
                            .endHz = 123.47f,
                            .gain = 1.0f,
                            .attackSec = 0.003f,
                            .decaySec = 0.030f,
                            .sustainLevel = 0.25f,
                            .releaseSec = 0.020f,
                        },
                        VoiceRecipe{
                            .waveform = Waveform::Noise,
                            .startSec = 0.000f,
                            .durationSec = 0.006f,
                            .gain = 0.50f,
                            .attackSec = 0.001f,
                            .decaySec = 0.003f,
                            .sustainLevel = 0.0f,
                            .releaseSec = 0.002f,
                            .noiseSeed = 0x54505404u,
                            .highPassHz = 1000.0f,
                        },
                    },
                    .targetPeak = 0.50f,
                    .removeDcOffset = true,
                },
                sampleRate);

        case SoundId::UiDropSwap:
            return RenderRecipe(
                SoundRecipe{
                    .voices = {
                        VoiceRecipe{
                            .waveform = Waveform::Noise,
                            .startSec = 0.000f,
                            .durationSec = 0.010f,
                            .gain = 0.90f,
                            .attackSec = 0.001f,
                            .decaySec = 0.005f,
                            .sustainLevel = 0.0f,
                            .releaseSec = 0.003f,
                            .noiseSeed = 0x54505405u,
                            .lowPassHz = 2800.0f,
                            .highPassHz = 500.0f,
                        },
                        VoiceRecipe{
                            .waveform = Waveform::Noise,
                            .startSec = 0.030f,
                            .durationSec = 0.010f,
                            .gain = 1.00f,
                            .attackSec = 0.001f,
                            .decaySec = 0.005f,
                            .sustainLevel = 0.0f,
                            .releaseSec = 0.003f,
                            .noiseSeed = 0x54505406u,
                            .lowPassHz = 3200.0f,
                            .highPassHz = 600.0f,
                        },
                        VoiceRecipe{
                            .waveform = Waveform::Noise,
                            .startSec = 0.040f,
                            .durationSec = 0.030f,
                            .gain = 0.04f,
                            .attackSec = 0.002f,
                            .decaySec = 0.015f,
                            .sustainLevel = 0.0f,
                            .releaseSec = 0.012f,
                            .noiseSeed = 0x54505407u,
                            .lowPassHz = 700.0f,
                        },
                    },
                    .targetPeak = 0.55f,
                    .removeDcOffset = true,
                },
                sampleRate);

        case SoundId::UiCaptureStart:
            return RenderRecipe(
                SoundRecipe{
                    .voices = {
                        VoiceRecipe{
                            .waveform = Waveform::Square,
                            .startSec = 0.000f,
                            .durationSec = 0.050f,
                            .startHz = 523.25f,
                            .endHz = 523.25f,
                            .gain = 0.75f,
                            .attackSec = 0.002f,
                            .decaySec = 0.010f,
                            .sustainLevel = 0.75f,
                            .releaseSec = 0.010f,
                        },
                        VoiceRecipe{
                            .waveform = Waveform::Square,
                            .startSec = 0.060f,
                            .durationSec = 0.050f,
                            .startHz = 659.25f,
                            .endHz = 659.25f,
                            .gain = 0.75f,
                            .attackSec = 0.002f,
                            .decaySec = 0.010f,
                            .sustainLevel = 0.75f,
                            .releaseSec = 0.010f,
                        },
                        VoiceRecipe{
                            .waveform = Waveform::Square,
                            .startSec = 0.120f,
                            .durationSec = 0.050f,
                            .startHz = 783.99f,
                            .endHz = 783.99f,
                            .gain = 0.80f,
                            .attackSec = 0.002f,
                            .decaySec = 0.010f,
                            .sustainLevel = 0.75f,
                            .releaseSec = 0.010f,
                        },
                        VoiceRecipe{
                            .waveform = Waveform::Sine,
                            .startSec = 0.170f,
                            .durationSec = 0.010f,
                            .startHz = 783.99f,
                            .endHz = 783.99f,
                            .gain = 1e-6f,
                        },
                    },
                    .targetPeak = 0.50f,
                    .removeDcOffset = true,
                },
                sampleRate);

        case SoundId::UiCaptureSaved:
            return RenderRecipe(
                SoundRecipe{
                    .voices = {
                        VoiceRecipe{
                            .waveform = Waveform::Triangle,
                            .startSec = 0.000f,
                            .durationSec = 0.100f,
                            .startHz = 523.25f,
                            .endHz = 523.25f,
                            .gain = 0.80f,
                            .attackSec = 0.004f,
                            .decaySec = 0.040f,
                            .sustainLevel = 0.35f,
                            .releaseSec = 0.025f,
                        },
                        VoiceRecipe{
                            .waveform = Waveform::Triangle,
                            .startSec = 0.060f,
                            .durationSec = 0.100f,
                            .startHz = 659.25f,
                            .endHz = 659.25f,
                            .gain = 0.90f,
                            .attackSec = 0.004f,
                            .decaySec = 0.040f,
                            .sustainLevel = 0.35f,
                            .releaseSec = 0.025f,
                        },
                    },
                    .targetPeak = 0.55f,
                    .removeDcOffset = true,
                },
                sampleRate);

        case SoundId::UiCancel:
            return RenderRecipe(
                SoundRecipe{
                    .voices = {
                        VoiceRecipe{
                            .waveform = Waveform::Square,
                            .startSec = 0.000f,
                            .durationSec = 0.080f,
                            .startHz = 392.00f,
                            .endHz = 293.66f,
                            .expSweep = true,
                            .gain = 0.85f,
                            .attackSec = 0.002f,
                            .decaySec = 0.025f,
                            .sustainLevel = 0.50f,
                            .releaseSec = 0.020f,
                            .lowPassHz = 1400.0f,
                        },
                    },
                    .targetPeak = 0.50f,
                    .removeDcOffset = true,
                },
                sampleRate);

        case SoundId::UiError:
            return RenderRecipe(
                SoundRecipe{
                    .voices = {
                        VoiceRecipe{
                            .waveform = Waveform::Square,
                            .startSec = 0.000f,
                            .durationSec = 0.250f,
                            .startHz = 110.00f,
                            .endHz = 110.00f,
                            .gain = 0.90f,
                            .attackSec = 0.004f,
                            .decaySec = 0.040f,
                            .sustainLevel = 0.80f,
                            .releaseSec = 0.030f,
                            .lowPassHz = 1800.0f,
                            .tremoloHz = 24.0f,
                            .tremoloDepth = 0.65f,
                        },
                    },
                    .targetPeak = 0.55f,
                    .removeDcOffset = true,
                },
                sampleRate);

        case SoundId::UiBootSplash:
            return RenderRecipe(
                SoundRecipe{
                    .voices = {
                        VoiceRecipe{
                            .waveform = Waveform::Sine,
                            .startSec = 0.000f,
                            .durationSec = 0.600f,
                            .startHz = 61.74f,
                            .endHz = 61.74f,
                            .gain = 0.90f,
                            .attackSec = 0.180f,
                            .decaySec = 0.150f,
                            .sustainLevel = 0.70f,
                            .releaseSec = 0.180f,
                            .lowPassHz = 220.0f,
                        },
                        VoiceRecipe{
                            .waveform = Waveform::Noise,
                            .startSec = 0.080f,
                            .durationSec = 0.012f,
                            .gain = 0.18f,
                            .attackSec = 0.001f,
                            .decaySec = 0.005f,
                            .sustainLevel = 0.0f,
                            .releaseSec = 0.004f,
                            .noiseSeed = 0x54505410u,
                            .highPassHz = 1400.0f,
                        },
                        VoiceRecipe{
                            .waveform = Waveform::Noise,
                            .startSec = 0.220f,
                            .durationSec = 0.010f,
                            .gain = 0.14f,
                            .attackSec = 0.001f,
                            .decaySec = 0.004f,
                            .sustainLevel = 0.0f,
                            .releaseSec = 0.003f,
                            .noiseSeed = 0x54505411u,
                            .highPassHz = 1800.0f,
                        },
                        VoiceRecipe{
                            .waveform = Waveform::Noise,
                            .startSec = 0.360f,
                            .durationSec = 0.010f,
                            .gain = 0.12f,
                            .attackSec = 0.001f,
                            .decaySec = 0.004f,
                            .sustainLevel = 0.0f,
                            .releaseSec = 0.003f,
                            .noiseSeed = 0x54505412u,
                            .highPassHz = 2200.0f,
                        },
                    },
                    .targetPeak = 0.45f,
                    .removeDcOffset = true,
                },
                sampleRate);
        }

        return {};
    }

    std::vector<int16_t> FloatToPcm16(const std::vector<float>& monoPcm)
    {
        std::vector<int16_t> out;
        out.reserve(monoPcm.size());

        for (const float sample : monoPcm)
        {
            if (!std::isfinite(sample))
            {
                out.push_back(0);
                continue;
            }

            const float clamped = std::clamp(sample, -1.0f, 1.0f);
            const long long quantized = std::clamp(
                std::llround(static_cast<double>(clamped) * 32767.0),
                static_cast<long long>(std::numeric_limits<int16_t>::min()),
                static_cast<long long>(std::numeric_limits<int16_t>::max()));
            out.push_back(static_cast<int16_t>(quantized));
        }

        return out;
    }
}
