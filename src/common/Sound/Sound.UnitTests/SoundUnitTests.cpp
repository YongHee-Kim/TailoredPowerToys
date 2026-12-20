#include "CppUnitTest.h"

#include "SoundPlayer.h"
#include "SoundSynth.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace PowerToys::Sound;

namespace
{
    struct PresetExpectation
    {
        SoundId id;
        uint32_t expectedDurationMs;
    };

    constexpr std::array<PresetExpectation, 16> kPresetExpectations = { {
        { SoundId::DisplayToggleSecond, 670 },
        { SoundId::DisplayTogglePc, 670 },
        { SoundId::DisplayToggleExtend, 740 },
        { SoundId::DisplayToggleDuplicate, 670 },
        { SoundId::DisplayToggleFailure, 540 },
        { SoundId::UiTileOn, 100 },
        { SoundId::UiTileOff, 120 },
        { SoundId::UiHoverTick, 12 },
        { SoundId::UiMenuOpen, 50 },
        { SoundId::UiDragPickup, 60 },
        { SoundId::UiDropSwap, 70 },
        { SoundId::UiCaptureStart, 180 },
        { SoundId::UiCaptureSaved, 160 },
        { SoundId::UiCancel, 80 },
        { SoundId::UiError, 250 },
        { SoundId::UiBootSplash, 600 },
    } };
}

namespace SoundUnitTests
{
    TEST_CLASS(SoundEngineTests)
    {
    public:
        TEST_METHOD(NoteToHzParsesNaturalSharpsFlatsAndRejectsInvalid)
        {
            const auto a4 = NoteToHz("A4");
            Assert::IsTrue(a4.has_value());
            Assert::AreEqual(440.0f, *a4, 0.001f);

            const auto c4 = NoteToHz("C4");
            Assert::IsTrue(c4.has_value());
            Assert::AreEqual(261.63f, *c4, 0.01f);

            const auto e4 = NoteToHz("E4");
            Assert::IsTrue(e4.has_value());
            Assert::AreEqual(329.63f, *e4, 0.01f);

            const auto g4 = NoteToHz("G4");
            Assert::IsTrue(g4.has_value());
            Assert::AreEqual(392.00f, *g4, 0.01f);

            const auto c5 = NoteToHz("C5");
            Assert::IsTrue(c5.has_value());
            Assert::AreEqual(523.25f, *c5, 0.01f);

            const auto bb2 = NoteToHz("Bb2");
            Assert::IsTrue(bb2.has_value());
            Assert::AreEqual(116.54f, *bb2, 0.01f);

            const auto e3 = NoteToHz("E3");
            Assert::IsTrue(e3.has_value());
            Assert::AreEqual(164.81f, *e3, 0.01f);

            const auto fSharp4 = NoteToHz("F#4");
            const auto gFlat4 = NoteToHz("Gb4");
            Assert::IsTrue(fSharp4.has_value());
            Assert::IsTrue(gFlat4.has_value());
            Assert::AreEqual(*fSharp4, *gFlat4, 0.0001f);

            Assert::IsFalse(NoteToHz("").has_value());
            Assert::IsFalse(NoteToHz("H4").has_value());
            Assert::IsFalse(NoteToHz("C9").has_value());
            Assert::IsFalse(NoteToHz("C-1").has_value());
            Assert::IsFalse(NoteToHz("C##4").has_value());
        }

        TEST_METHOD(MidiToHzMatchesStandardTuning)
        {
            Assert::AreEqual(440.0f, MidiToHz(69), 0.001f);
            Assert::AreEqual(261.63f, MidiToHz(60), 0.01f);
            Assert::AreEqual(880.0f, MidiToHz(81), 0.001f);
            Assert::AreEqual(220.0f, MidiToHz(57), 0.001f);
            Assert::AreEqual(110.0f, MidiToHz(45), 0.001f);
        }

        TEST_METHOD(RenderChimeProducesExpectedLengthPeakAndEdgeFades)
        {
            const std::vector<float> second = RenderPreset(SoundId::DisplayToggleSecond, kDefaultSampleRate);
            Assert::AreEqual(static_cast<size_t>(32160), second.size());

            const std::vector<float> extend = RenderPreset(SoundId::DisplayToggleExtend, kDefaultSampleRate);
            Assert::AreEqual(static_cast<size_t>(35520), extend.size());

            float peak = 0.0f;
            for (const float sample : second)
            {
                peak = std::max(peak, std::fabs(sample));
            }
            Assert::IsTrue(peak >= 0.50f && peak <= 0.56f, L"Chime peak must lie in [0.50, 0.56]");

            Assert::IsTrue(std::fabs(second.front()) < 0.01f);
            Assert::IsTrue(std::fabs(second.back()) < 0.01f);
            for (size_t i = 0; i < 48; ++i)
            {
                Assert::IsTrue(std::fabs(second[i]) < 0.10f);
                Assert::IsTrue(std::fabs(second[second.size() - 1 - i]) < 0.05f);
            }
        }

        TEST_METHOD(RenderRecipeIsDeterministicWithSeededNoise)
        {
            const SoundRecipe recipe{
                .voices = {
                    VoiceRecipe{
                        .waveform = Waveform::Noise,
                        .startSec = 0.0f,
                        .durationSec = 0.05f,
                        .gain = 0.8f,
                        .noiseSeed = 0x12345678u,
                        .highPassHz = 800.0f,
                    },
                    VoiceRecipe{
                        .waveform = Waveform::Square,
                        .startSec = 0.01f,
                        .durationSec = 0.06f,
                        .startHz = 330.0f,
                        .endHz = 660.0f,
                        .expSweep = true,
                        .gain = 0.6f,
                        .bitDepth = 6,
                        .sampleRateHold = 3,
                        .echoDelayMs = 15.0f,
                        .echoFeedback = 0.3f,
                    },
                },
                .targetPeak = 0.55f,
                .removeDcOffset = true,
            };

            const std::vector<float> first = RenderRecipe(recipe, kDefaultSampleRate);
            const std::vector<float> second = RenderRecipe(recipe, kDefaultSampleRate);
            Assert::IsTrue(!first.empty());
            Assert::AreEqual(first.size(), second.size());
            Assert::IsTrue(first == second);
        }

        TEST_METHOD(AllPresetsRenderCleanlyWithoutClippingDcOrClicks)
        {
            const size_t toleranceSamples = (kDefaultSampleRate * 2) / 1000;

            for (const PresetExpectation& expectation : kPresetExpectations)
            {
                const std::vector<float> pcm = RenderPreset(expectation.id, kDefaultSampleRate);
                Assert::IsTrue(!pcm.empty(), L"Preset buffer must not be empty");

                const size_t expectedSamples = (kDefaultSampleRate * expectation.expectedDurationMs) / 1000;
                const size_t diff = (pcm.size() > expectedSamples) ? (pcm.size() - expectedSamples) : (expectedSamples - pcm.size());
                Assert::IsTrue(diff <= toleranceSamples, L"Preset duration outside +-2 ms tolerance");

                double sum = 0.0;
                float maxAbs = 0.0f;
                for (const float sample : pcm)
                {
                    Assert::IsTrue(std::isfinite(sample), L"Preset contains NaN or Inf");
                    maxAbs = std::max(maxAbs, std::fabs(sample));
                    sum += static_cast<double>(sample);
                }

                Assert::IsTrue(maxAbs <= 1.0f, L"Preset clips above 1.0");
                Assert::IsTrue(std::fabs(pcm.front()) < 0.05f, L"Preset starts with click");
                Assert::IsTrue(std::fabs(pcm.back()) < 0.05f, L"Preset ends with click");

                const double mean = sum / static_cast<double>(pcm.size());
                Assert::IsTrue(std::fabs(mean) < 0.02, L"Preset has excessive DC offset");
            }
        }

        TEST_METHOD(FloatToPcm16ClampsOutOfRangeSamples)
        {
            const std::vector<float> input = {
                0.0f,
                1.0f,
                -1.0f,
                2.5f,
                -3.0f,
                std::numeric_limits<float>::quiet_NaN(),
                std::numeric_limits<float>::infinity(),
                -std::numeric_limits<float>::infinity(),
            };

            const std::vector<int16_t> pcm16 = FloatToPcm16(input);
            Assert::AreEqual(input.size(), pcm16.size());
            Assert::AreEqual(static_cast<int>(0), static_cast<int>(pcm16[0]));
            Assert::AreEqual(static_cast<int>(32767), static_cast<int>(pcm16[1]));
            Assert::AreEqual(static_cast<int>(-32767), static_cast<int>(pcm16[2]));
            Assert::AreEqual(static_cast<int>(32767), static_cast<int>(pcm16[3]));
            Assert::AreEqual(static_cast<int>(-32767), static_cast<int>(pcm16[4]));
            Assert::AreEqual(static_cast<int>(0), static_cast<int>(pcm16[5]));
            Assert::AreEqual(static_cast<int>(0), static_cast<int>(pcm16[6]));
            Assert::AreEqual(static_cast<int>(0), static_cast<int>(pcm16[7]));
        }

        TEST_METHOD(SoundPlayerLifecycleIsSafeWithOrWithoutAudioDevice)
        {
            SoundPlayer player;
            const bool initialized = player.Initialize();
            Assert::AreEqual(initialized, player.IsAvailable());

            player.SetVolume(1.5f);
            Assert::AreEqual(1.0f, player.GetVolume(), 0.0001f);
            player.SetVolume(-0.25f);
            Assert::AreEqual(0.0f, player.GetVolume(), 0.0001f);
            player.SetVolume(0.4f);
            Assert::AreEqual(0.4f, player.GetVolume(), 0.0001f);

            player.SetMuted(true);
            Assert::IsTrue(player.IsMuted());
            player.PlayPreset(SoundId::UiHoverTick);

            player.SetMuted(false);
            Assert::IsFalse(player.IsMuted());
            player.PlayPreset(SoundId::UiHoverTick);
            player.WaitUntilDrained(250);

            player.Shutdown();
            Assert::IsFalse(player.IsEngineRunning());
            Assert::IsFalse(player.IsAvailable());
        }
    };
}
