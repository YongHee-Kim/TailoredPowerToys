#include "pch.h"

#include "SvgBmpWriter.h"
#include "SvgRenderEngine.h"
#include "SvgSettings.h"

#include <span>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace
{
    std::vector<uint8_t> ToBytes(std::string_view text)
    {
        std::vector<uint8_t> bytes;
        bytes.reserve(text.size());
        for (const char ch : text)
        {
            bytes.push_back(static_cast<uint8_t>(ch));
        }
        return bytes;
    }

    struct PixelBgra
    {
        uint8_t b{ 0 };
        uint8_t g{ 0 };
        uint8_t r{ 0 };
        uint8_t a{ 0 };
    };

    PixelBgra SamplePixel(const SvgRenderedImage& img, uint32_t x, uint32_t y)
    {
        const size_t offset = static_cast<size_t>(y) * static_cast<size_t>(img.stride) + static_cast<size_t>(x) * 4u;
        return {
            img.bgraPixels[offset + 0u],
            img.bgraPixels[offset + 1u],
            img.bgraPixels[offset + 2u],
            img.bgraPixels[offset + 3u],
        };
    }

    struct UniqueHBitmap
    {
        HBITMAP handle{ nullptr };

        explicit UniqueHBitmap(HBITMAP h) noexcept :
            handle(h)
        {
        }
        ~UniqueHBitmap() noexcept
        {
            if (handle != nullptr)
            {
                DeleteObject(handle);
            }
        }
        UniqueHBitmap(const UniqueHBitmap&) = delete;
        UniqueHBitmap& operator=(const UniqueHBitmap&) = delete;
        UniqueHBitmap(UniqueHBitmap&&) = delete;
        UniqueHBitmap& operator=(UniqueHBitmap&&) = delete;
    };
}

namespace SvgMarkdownUnitTests
{
    TEST_CLASS(SvgRenderTests)
    {
    public:
        TEST_METHOD(RedSquareRendersOpaqueRedPixels)
        {
            constexpr std::string_view kSvg =
                R"(<svg xmlns="http://www.w3.org/2000/svg" width="100" height="100">)"
                R"(<rect x="0" y="0" width="100" height="100" fill="#ff0000"/>)"
                R"(</svg>)";

            const auto bytes = ToBytes(kSvg);
            const SvgRenderResult res = RenderSvgToBgra(bytes, 128);
            Assert::IsTrue(res.ok, res.errorMessage.c_str());
            Assert::AreEqual(128u, res.image.width);
            Assert::AreEqual(128u, res.image.height);

            const PixelBgra center = SamplePixel(res.image, 64, 64);
            Assert::AreEqual(static_cast<uint8_t>(255), center.a);
            Assert::IsTrue(center.r > 240);
            Assert::IsTrue(center.g < 15);
            Assert::IsTrue(center.b < 15);
        }

        TEST_METHOD(TransparentNonSquarePreservesAspectAndAlpha)
        {
            constexpr std::string_view kSvg =
                R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 200 100">)"
                R"(<rect x="75" y="25" width="50" height="50" fill="#0066ff"/>)"
                R"(</svg>)";

            const auto bytes = ToBytes(kSvg);
            const SvgRenderResult res = RenderSvgToBgra(bytes, 256);
            Assert::IsTrue(res.ok, res.errorMessage.c_str());
            Assert::AreEqual(256u, res.image.width);
            Assert::AreEqual(128u, res.image.height);

            const PixelBgra corner = SamplePixel(res.image, 4, 4);
            Assert::AreEqual(static_cast<uint8_t>(0), corner.a);

            const PixelBgra inside = SamplePixel(res.image, 128, 64);
            Assert::AreEqual(static_cast<uint8_t>(255), inside.a);
            Assert::IsTrue(inside.b > 240);
            Assert::IsTrue(inside.g > 85 && inside.g < 120);
            Assert::IsTrue(inside.r < 15);
        }

        TEST_METHOD(MissingDimensionsFallsBackToSquare512)
        {
            constexpr std::string_view kSvg =
                R"(<svg xmlns="http://www.w3.org/2000/svg"><circle cx="256" cy="256" r="100" fill="#00ff00"/></svg>)";

            const auto bytes = ToBytes(kSvg);
            const SvgDimensions dims = ExtractSvgNaturalSize(bytes);
            Assert::AreEqual(512.0f, dims.width, 0.01f);
            Assert::AreEqual(512.0f, dims.height, 0.01f);

            const SvgRenderResult res = RenderSvgToBgra(bytes, 64);
            Assert::IsTrue(res.ok, res.errorMessage.c_str());
            Assert::AreEqual(64u, res.image.width);
            Assert::AreEqual(64u, res.image.height);
        }

        TEST_METHOD(MaxDimClampsLowValuesTo16)
        {
            Assert::AreEqual(16u, ClampSvgMaxDim(1));
            Assert::AreEqual(16u, ClampSvgMaxDim(8));
            Assert::AreEqual(4096u, ClampSvgMaxDim(9000));

            constexpr std::string_view kSvg =
                R"(<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64"><rect width="64" height="64" fill="#ff0000"/></svg>)";
            const auto bytes = ToBytes(kSvg);
            const SvgRenderResult res = RenderSvgToBgra(bytes, 4);
            Assert::IsTrue(res.ok, res.errorMessage.c_str());
            Assert::AreEqual(16u, res.image.width);
            Assert::AreEqual(16u, res.image.height);
        }

        TEST_METHOD(BmpRoundTripWithLoadImageWPreservesDimensionsAndPixels)
        {
            constexpr std::string_view kSvg =
                R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 120 60">)"
                R"(<rect x="30" y="10" width="60" height="40" fill="#ff0000"/>)"
                R"(</svg>)";

            const auto bytes = ToBytes(kSvg);
            const SvgRenderResult res = RenderSvgToBgra(bytes, 120);
            Assert::IsTrue(res.ok, res.errorMessage.c_str());
            Assert::AreEqual(120u, res.image.width);
            Assert::AreEqual(60u, res.image.height);

            const std::filesystem::path tempBmp = std::filesystem::temp_directory_path() / L"pt_svg_test_roundtrip.bmp";
            const bool wrote = WriteSvgBmp32(tempBmp, res.image.width, res.image.height, res.image.bgraPixels, res.image.stride);
            Assert::IsTrue(wrote);

            const UniqueHBitmap hbmp(static_cast<HBITMAP>(LoadImageW(nullptr, tempBmp.c_str(), IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION)));
            Assert::IsNotNull(hbmp.handle);

            BITMAP bm{};
            const int gotObj = GetObjectW(hbmp.handle, sizeof(bm), &bm);
            Assert::IsTrue(gotObj > 0);
            Assert::AreEqual(120L, bm.bmWidth);
            Assert::AreEqual(60L, bm.bmHeight);
            Assert::AreEqual(static_cast<WORD>(32), bm.bmBitsPixel);
            Assert::IsNotNull(bm.bmBits);

            // LoadImageW creates bottom-up DIB section by default for positive biHeight.
            const auto pixels = std::span<const uint8_t>(
                static_cast<const uint8_t*>(bm.bmBits),
                static_cast<size_t>(bm.bmWidthBytes) * static_cast<size_t>(bm.bmHeight));

            // Row 0 is bottom edge (transparent corner); center row 30 col 60 is red opaque.
            const size_t cornerOff = 2u * 4u;
            Assert::AreEqual(static_cast<uint8_t>(0), pixels[cornerOff + 3u]);

            const size_t centerOff = 30u * static_cast<size_t>(bm.bmWidthBytes) + 60u * 4u;
            Assert::AreEqual(static_cast<uint8_t>(255), pixels[centerOff + 3u]);
            Assert::IsTrue(pixels[centerOff + 2u] > 240);
            Assert::IsTrue(pixels[centerOff + 1u] < 15);
            Assert::IsTrue(pixels[centerOff + 0u] < 15);

            std::error_code ec;
            std::filesystem::remove(tempBmp, ec);
        }

        TEST_METHOD(RejectsEmptyMalformedAndNonSvgInputs)
        {
            const std::vector<uint8_t> empty;
            Assert::IsFalse(RenderSvgToBgra(empty, 128).ok);

            const auto ws = ToBytes("   \r\n\t  ");
            Assert::IsFalse(RenderSvgToBgra(ws, 128).ok);

            const auto html = ToBytes("<html><body><p>Not SVG</p></body></html>");
            Assert::IsFalse(RenderSvgToBgra(html, 128).ok);

            const auto malformed = ToBytes(R"(<svg xmlns="http://www.w3.org/2000/svg"><rect fill="red")");
            Assert::IsFalse(RenderSvgToBgra(malformed, 128).ok);
        }

        TEST_METHOD(SvgSettingsParsesBareWrappedAndPropertiesFormats)
        {
            // Default when empty or malformed.
            const SvgSettings def1 = ParseSvgSettingsJson("");
            Assert::AreEqual(static_cast<int>(SvgBackgroundMode::Default), static_cast<int>(def1.backgroundMode));
            Assert::AreEqual(0xFFFFFFu, def1.solidColorRgb);
            Assert::AreEqual(static_cast<int>(SvgCheckeredShade::Light), static_cast<int>(def1.checkeredShade));

            const SvgSettings def2 = ParseSvgSettingsJson("{ not json");
            Assert::AreEqual(static_cast<int>(SvgBackgroundMode::Default), static_cast<int>(def2.backgroundMode));

            // Bare values at root.
            const SvgSettings solid = ParseSvgSettingsJson(R"({
                "svg-previewer-background-color-mode": 1,
                "svg-previewer-background-solid-color": "#12abEF",
                "svg-previewer-background-checkered-shade": 1
            })");
            Assert::AreEqual(static_cast<int>(SvgBackgroundMode::Solid), static_cast<int>(solid.backgroundMode));
            Assert::AreEqual(0x12ABEFu, solid.solidColorRgb);
            Assert::AreEqual(static_cast<int>(SvgCheckeredShade::Dark), static_cast<int>(solid.checkeredShade));

            // Wrapped {"value": ...} at root.
            const SvgSettings wrapped = ParseSvgSettingsJson(R"({
                "svg-previewer-background-color-mode": { "value": 2 },
                "svg-previewer-background-solid-color": { "value": "#003366" },
                "svg-previewer-background-checkered-shade": { "value": 1 }
            })");
            Assert::AreEqual(static_cast<int>(SvgBackgroundMode::Checkered), static_cast<int>(wrapped.backgroundMode));
            Assert::AreEqual(0x003366u, wrapped.solidColorRgb);
            Assert::AreEqual(static_cast<int>(SvgCheckeredShade::Dark), static_cast<int>(wrapped.checkeredShade));

            // PowerToys module settings.json {"properties": { ... }}.
            const SvgSettings ptFormat = ParseSvgSettingsJson(R"({
                "name": "File Explorer",
                "properties": {
                    "svg-previewer-background-color-mode": { "value": 2 },
                    "svg-previewer-background-solid-color": { "value": "#FF8800" },
                    "svg-previewer-background-checkered-shade": { "value": 0 }
                }
            })");
            Assert::AreEqual(static_cast<int>(SvgBackgroundMode::Checkered), static_cast<int>(ptFormat.backgroundMode));
            Assert::AreEqual(0xFF8800u, ptFormat.solidColorRgb);
            Assert::AreEqual(static_cast<int>(SvgCheckeredShade::Light), static_cast<int>(ptFormat.checkeredShade));

            // Hex parser validation.
            uint32_t rgb = 0;
            Assert::IsTrue(ParseHexColorRgb("#Aa11Bb", rgb));
            Assert::AreEqual(0xAA11BBu, rgb);
            Assert::IsFalse(ParseHexColorRgb("#12345", rgb));
            Assert::IsFalse(ParseHexColorRgb("#ZZZZZZ", rgb));
        }
    };
}
