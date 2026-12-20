#include "pch.h"

#include "ColorFormatEngine.h"
#include "ColorPickerSettings.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace ColorPickerCore;

namespace
{
    std::string FormatByName(RgbColor color, std::string_view name)
    {
        for (const auto& entry : GetDefaultColorFormats())
        {
            if (name == entry.name)
            {
                return FormatColor(color, entry.defaultFormat);
            }
        }
        Assert::Fail(L"Requested default color format name was not found");
    }

    const ColorFormatConfig* FindFormat(const ColorPickerSettings& settings, std::string_view name)
    {
        for (const auto& fmt : settings.colorFormats)
        {
            if (fmt.name == name)
            {
                return &fmt;
            }
        }
        return nullptr;
    }

    void AssertColorFormats(
        RgbColor color,
        const std::vector<std::pair<const char*, const char*>>& expected)
    {
        for (const auto& [name, exp] : expected)
        {
            const std::string actual = FormatByName(color, name);
            Assert::AreEqual(std::string(exp), actual, std::wstring(name, name + strlen(name)).c_str());
        }
    }
}

namespace ColorPickerUnitTests
{
    TEST_MODULE_INITIALIZE(ModuleInit)
    {
        try
        {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
        }
        catch (const winrt::hresult_error& ex)
        {
            if (ex.code() != RPC_E_CHANGED_MODE)
            {
                throw;
            }
        }
    }

    TEST_CLASS(ColorFormatEngineTests)
    {
    public:
        TEST_METHOD(DefaultFormats_CountAndOrder)
        {
            const auto& defaults = GetDefaultColorFormats();
            Assert::AreEqual<size_t>(16, defaults.size());
            Assert::AreEqual(std::string("HEX"), std::string(defaults[0].name));
            Assert::IsTrue(defaults[0].defaultEnabled);
            Assert::AreEqual(std::string("RGB"), std::string(defaults[1].name));
            Assert::IsTrue(defaults[1].defaultEnabled);
            Assert::AreEqual(std::string("HSL"), std::string(defaults[2].name));
            Assert::IsTrue(defaults[2].defaultEnabled);
            for (size_t i = 3; i < defaults.size(); ++i)
            {
                Assert::IsFalse(defaults[i].defaultEnabled);
            }
            Assert::AreEqual(std::string("HEX Int"), std::string(defaults[15].name));
        }

        TEST_METHOD(All16Formats_Black)
        {
            constexpr RgbColor black{ 0, 0, 0, 255 };
            AssertColorFormats(black, {
                { "HEX", "000000" },
                { "RGB", "rgb(0, 0, 0)" },
                { "HSL", "hsl(0, 0%, 0%)" },
                { "HSV", "hsv(0, 0%, 0%)" },
                { "CMYK", "cmyk(0%, 0%, 0%, 100%)" },
                { "HSB", "hsb(0, 0%, 0%)" },
                { "HSI", "hsi(0, 0%, 0%)" },
                { "HWB", "hwb(0, 0%, 100%)" },
                { "NCol", "R0, 0%, 100%" },
                { "CIEXYZ", "XYZ(0, 0, 0)" },
                { "CIELAB", "CIELab(0, 0, 0)" },
                { "Oklab", "oklab(0, 0, 0)" },
                { "Oklch", "oklch(0, 0, 0)" },
                { "VEC4", "(0f, 0f, 0f, 1f)" },
                { "Decimal", "0" },
                { "HEX Int", "0xFF000000" },
            });
        }

        TEST_METHOD(All16Formats_White)
        {
            constexpr RgbColor white{ 255, 255, 255, 255 };
            AssertColorFormats(white, {
                { "HEX", "ffffff" },
                { "RGB", "rgb(255, 255, 255)" },
                { "HSL", "hsl(0, 0%, 100%)" },
                { "HSV", "hsv(0, 0%, 100%)" },
                { "CMYK", "cmyk(0%, 0%, 0%, 0%)" },
                { "HSB", "hsb(0, 0%, 100%)" },
                { "HSI", "hsi(0, 0%, 100%)" },
                { "HWB", "hwb(0, 100%, 0%)" },
                { "NCol", "R0, 100%, 0%" },
                { "CIEXYZ", "XYZ(95.05, 100, 108.91)" },
                { "CIELAB", "CIELab(100, 0, 0)" },
                { "Oklab", "oklab(1, 0, 0)" },
                { "Oklch", "oklch(1, 0, 0)" },
                { "VEC4", "(1f, 1f, 1f, 1f)" },
                { "Decimal", "16777215" },
                { "HEX Int", "0xFFFFFFFF" },
            });
        }

        TEST_METHOD(All16Formats_Red)
        {
            constexpr RgbColor red{ 255, 0, 0, 255 };
            AssertColorFormats(red, {
                { "HEX", "ff0000" },
                { "RGB", "rgb(255, 0, 0)" },
                { "HSL", "hsl(0, 100%, 50%)" },
                { "HSV", "hsv(0, 100%, 100%)" },
                { "CMYK", "cmyk(0%, 100%, 100%, 0%)" },
                { "HSB", "hsb(0, 100%, 100%)" },
                { "HSI", "hsi(0, 100%, 33%)" },
                { "HWB", "hwb(0, 0%, 0%)" },
                { "NCol", "R0, 0%, 0%" },
                { "CIEXYZ", "XYZ(41.24, 21.26, 1.93)" },
                { "CIELAB", "CIELab(53.24, 80.09, 67.2)" },
                { "Oklab", "oklab(0.63, 0.22, 0.13)" },
                { "Oklch", "oklch(0.63, 0.26, 29.23)" },
                { "VEC4", "(1f, 0f, 0f, 1f)" },
                { "Decimal", "255" },
                { "HEX Int", "0xFFFF0000" },
            });
        }

        TEST_METHOD(All16Formats_SampleBlue3498DB)
        {
            constexpr RgbColor blue{ 0x34, 0x98, 0xDB, 255 };
            AssertColorFormats(blue, {
                { "HEX", "3498db" },
                { "RGB", "rgb(52, 152, 219)" },
                { "HSL", "hsl(204, 70%, 53%)" },
                { "HSV", "hsv(204, 76%, 86%)" },
                { "CMYK", "cmyk(76%, 31%, 0%, 14%)" },
                { "HSB", "hsb(204, 76%, 86%)" },
                { "HSI", "hsi(204, 63%, 55%)" },
                { "HWB", "hwb(204, 20%, 14%)" },
                { "NCol", "C40, 20%, 14%" },
                { "CIEXYZ", "XYZ(25.43, 28.3, 71.14)" },
                { "CIELAB", "CIELab(60.16, -6.09, -42.23)" },
                { "Oklab", "oklab(0.65, -0.06, -0.12)" },
                { "Oklch", "oklch(0.65, 0.13, 242.69)" },
                { "VEC4", "(0.2f, 0.6f, 0.86f, 1f)" },
                { "Decimal", "14391348" },
                { "HEX Int", "0xFF3498DB" },
            });
        }

        TEST_METHOD(CustomTokens_AndEdgeCases)
        {
            constexpr RgbColor sample{ 0x34, 0x98, 0xDB, 0x80 };

            Assert::AreEqual(std::string("#3498DB"), FormatColor(sample, "#%ReX%GrX%BlX"));
            Assert::AreEqual(std::string("0.2f, 0.6f, 0.86f"), FormatColor(sample, "%Reff, %Grff, %Blff"));
            Assert::AreEqual(std::string(".2, .6, .86"), FormatColor(sample, "%ReF, %GrF, %BlF"));
            Assert::AreEqual(std::string("3 9 d / 3 9 D"), FormatColor(sample, "%Reh %Grh %Blh / %ReH %GrH %BlH"));
            Assert::AreEqual(std::string("20 60 86 50"), FormatColor(sample, "%Rep %Grp %Blp %Alp"));
            Assert::AreEqual(std::string("52 152 219 128"), FormatColor(sample, "%Reb %Grb %Blb %Alb"));
            Assert::AreEqual(std::string("14391348"), FormatColor(sample, "%Dv"));
            Assert::AreEqual(std::string("3447003"), FormatColor(sample, "%Dr"));
            Assert::AreEqual(std::string("Red"), FormatColor(RgbColor{ 255, 0, 0, 255 }, "%Na"));
            Assert::AreEqual(std::string("Black"), FormatColor(RgbColor{ 0, 0, 0, 255 }, "%Na"));
            Assert::AreEqual(std::string("White"), FormatColor(RgbColor{ 255, 255, 255, 255 }, "%Na"));
            Assert::AreEqual(std::string("DodgerBlue"), FormatColor(sample, "%Na"));
            Assert::AreEqual(std::string("abc%"), FormatColor(sample, "abc%"));
            Assert::AreEqual(std::string("abc%R"), FormatColor(sample, "abc%R"));
            Assert::AreEqual(std::string("%Zz"), FormatColor(sample, "%Zz"));
            Assert::AreEqual(std::string("%52"), FormatColor(sample, "%%Re"));
        }

        TEST_METHOD(HistoryColorString_RoundTripAndValidation)
        {
            const RgbColor color{ 52, 152, 219, 255 };
            const std::string encoded = FormatHistoryColor(color);
            Assert::AreEqual(std::string("255|52|152|219"), encoded);

            const auto parsed = ParseHistoryColor(encoded);
            Assert::IsTrue(parsed.has_value());
            Assert::IsTrue(*parsed == color);

            Assert::IsFalse(ParseHistoryColor("").has_value());
            Assert::IsFalse(ParseHistoryColor("255|52|152").has_value());
            Assert::IsFalse(ParseHistoryColor("255|52|152|219|1").has_value());
            Assert::IsFalse(ParseHistoryColor("256|0|0|0").has_value());
            Assert::IsFalse(ParseHistoryColor("-1|0|0|0").has_value());
            Assert::IsFalse(ParseHistoryColor("255|aa|0|0").has_value());
            Assert::IsFalse(ParseHistoryColor("255||0|0").has_value());
        }

        TEST_METHOD(ShadeVariations_PreservesCenterAndOrder)
        {
            const RgbColor base{ 0x34, 0x98, 0xDB, 255 };
            const auto shades = GetShadeVariations(base, 7);
            Assert::AreEqual<size_t>(7, shades.size());
            Assert::IsTrue(shades[3] == base);
            Assert::IsTrue(ConvertToHSLColor(shades[0]).l < ConvertToHSLColor(shades[3]).l);
            Assert::IsTrue(ConvertToHSLColor(shades[6]).l > ConvertToHSLColor(shades[3]).l);
        }
    };

    TEST_CLASS(ColorPickerSettingsTests)
    {
    public:
        TEST_METHOD(Defaults_OnMissingOrMalformedJson)
        {
            const auto empty = ParseSettingsJson("");
            Assert::IsFalse(empty.changeCursor);
            Assert::IsFalse(empty.showColorName);
            Assert::AreEqual(std::string("HEX"), empty.copiedColorRepresentation);
            Assert::AreEqual(1, static_cast<int>(empty.activationAction));
            Assert::AreEqual(0, static_cast<int>(empty.primaryClickAction));
            Assert::AreEqual(1, static_cast<int>(empty.middleClickAction));
            Assert::AreEqual(2, static_cast<int>(empty.secondaryClickAction));
            Assert::AreEqual(20, empty.colorHistoryLimit);
            Assert::AreEqual<size_t>(16, empty.colorFormats.size());

            const auto malformed = ParseSettingsJson("{not-json");
            Assert::AreEqual(20, malformed.colorHistoryLimit);
            Assert::AreEqual(std::string("HEX"), malformed.copiedColorRepresentation);
            Assert::AreEqual<size_t>(16, malformed.colorFormats.size());
        }

        TEST_METHOD(RoundTrip_SerializeAndParse)
        {
            ColorPickerSettings original = MakeDefaultSettings();
            original.changeCursor = true;
            original.showColorName = true;
            original.copiedColorRepresentation = "RGB";
            original.activationAction = ActivationAction::OpenEditor;
            original.primaryClickAction = ClickAction::PickColorAndClose;
            original.middleClickAction = ClickAction::Close;
            original.secondaryClickAction = ClickAction::PickColorThenEditor;
            original.colorHistoryLimit = 42;
            original.activationShortcut = HotkeyConfig{ true, true, false, false, 0x50, L"P" };
            original.colorFormats[3].enabled = true; // HSV
            original.colorFormats.push_back(ColorFormatConfig{ "Custom", true, "#%ReX%GrX%BlX" });

            const std::string jsonText = SerializeSettingsJson(original);
            const ColorPickerSettings loaded = ParseSettingsJson(jsonText);

            Assert::IsTrue(loaded.changeCursor);
            Assert::IsTrue(loaded.showColorName);
            Assert::AreEqual(std::string("RGB"), loaded.copiedColorRepresentation);
            Assert::AreEqual(static_cast<int>(ActivationAction::OpenEditor), static_cast<int>(loaded.activationAction));
            Assert::AreEqual(static_cast<int>(ClickAction::PickColorAndClose), static_cast<int>(loaded.primaryClickAction));
            Assert::AreEqual(static_cast<int>(ClickAction::Close), static_cast<int>(loaded.middleClickAction));
            Assert::AreEqual(static_cast<int>(ClickAction::PickColorThenEditor), static_cast<int>(loaded.secondaryClickAction));
            Assert::AreEqual(42, loaded.colorHistoryLimit);
            Assert::IsTrue(loaded.activationShortcut.win);
            Assert::IsTrue(loaded.activationShortcut.ctrl);
            Assert::IsFalse(loaded.activationShortcut.alt);
            Assert::IsFalse(loaded.activationShortcut.shift);
            Assert::AreEqual(0x50, loaded.activationShortcut.code);
            Assert::AreEqual(std::wstring(L"P"), loaded.activationShortcut.key);

            const auto* hsv = FindFormat(loaded, "HSV");
            Assert::IsNotNull(hsv);
            Assert::IsTrue(hsv->enabled);

            const auto* custom = FindFormat(loaded, "Custom");
            Assert::IsNotNull(custom);
            Assert::IsTrue(custom->enabled);
            Assert::AreEqual(std::string("#%ReX%GrX%BlX"), custom->format);
        }

        TEST_METHOD(BoolFormats_AcceptBareAndWrapped)
        {
            const std::string bare = R"({"properties":{"changecursor":true,"showcolorname":true}})";
            const auto s1 = ParseSettingsJson(bare);
            Assert::IsTrue(s1.changeCursor);
            Assert::IsTrue(s1.showColorName);

            const std::string wrapped = R"({"properties":{"changecursor":{"value":true},"showcolorname":{"value":false}}})";
            const auto s2 = ParseSettingsJson(wrapped);
            Assert::IsTrue(s2.changeCursor);
            Assert::IsFalse(s2.showColorName);
        }

        TEST_METHOD(Clamping_EnumsAndHistoryLimit)
        {
            const std::string high = R"({"properties":{"activationaction":9,"primaryclickaction":9,"middleclickaction":-5,"secondaryclickaction":42,"colorhistorylimit":500}})";
            const auto sHigh = ParseSettingsJson(high);
            Assert::AreEqual(1, static_cast<int>(sHigh.activationAction));
            Assert::AreEqual(2, static_cast<int>(sHigh.primaryClickAction));
            Assert::AreEqual(0, static_cast<int>(sHigh.middleClickAction));
            Assert::AreEqual(2, static_cast<int>(sHigh.secondaryClickAction));
            Assert::AreEqual(100, sHigh.colorHistoryLimit);

            const std::string low = R"({"properties":{"activationaction":-2,"colorhistorylimit":0}})";
            const auto sLow = ParseSettingsJson(low);
            Assert::AreEqual(0, static_cast<int>(sLow.activationAction));
            Assert::AreEqual(1, sLow.colorHistoryLimit);
        }

        TEST_METHOD(HistoryJson_RoundTripDedupTruncateAndSkipMalformed)
        {
            const std::string mixed = R"(["255|52|152|219","bad",123,"255|255|0|0","999|0|0|0","255|0|0|0"])";
            auto history = ParseColorHistoryJson(mixed);
            Assert::AreEqual<size_t>(3, history.size());
            Assert::IsTrue(history[0] == RgbColor{ 52, 152, 219, 255 });
            Assert::IsTrue(history[1] == RgbColor{ 255, 0, 0, 255 });
            Assert::IsTrue(history[2] == RgbColor{ 0, 0, 0, 255 });

            // Duplicate moves to front without duplicating.
            PrependColorHistory(history, RgbColor{ 0, 0, 0, 255 }, 3);
            Assert::AreEqual<size_t>(3, history.size());
            Assert::IsTrue(history[0] == RgbColor{ 0, 0, 0, 255 });
            Assert::IsTrue(history[1] == RgbColor{ 52, 152, 219, 255 });

            // Truncates to limit.
            PrependColorHistory(history, RgbColor{ 255, 255, 255, 255 }, 2);
            Assert::AreEqual<size_t>(2, history.size());
            Assert::IsTrue(history[0] == RgbColor{ 255, 255, 255, 255 });
            Assert::IsTrue(history[1] == RgbColor{ 0, 0, 0, 255 });

            const std::string serialized = SerializeColorHistoryJson(history);
            const auto reparsed = ParseColorHistoryJson(serialized);
            Assert::AreEqual<size_t>(2, reparsed.size());
            Assert::IsTrue(reparsed[0] == history[0]);
            Assert::IsTrue(reparsed[1] == history[1]);
        }
    };
}
