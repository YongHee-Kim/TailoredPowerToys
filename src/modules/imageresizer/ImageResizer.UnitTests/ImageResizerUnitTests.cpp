#include "CppUnitTest.h"

#include <ResizeMath.h>
#include <ResizeModels.h>
#include <ResizeSettings.h>
#include <WicResizeEngine.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <chrono>
#include <filesystem>
#include <set>
#include <vector>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace imageresizer;
using Microsoft::WRL::ComPtr;

namespace
{
    struct TempDir
    {
        std::filesystem::path path;
        explicit TempDir(const wchar_t* tag)
        {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            path = std::filesystem::temp_directory_path() / (std::wstring(tag) + L"_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(stamp));
            std::filesystem::create_directories(path);
        }
        ~TempDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    };

    void WriteSolidImage(const std::wstring& path, const GUID& container, UINT w, UINT h)
    {
        ComPtr<IWICImagingFactory> factory;
        Assert::IsTrue(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory2, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))));

        ComPtr<IWICStream> stream;
        Assert::IsTrue(SUCCEEDED(factory->CreateStream(&stream)));
        Assert::IsTrue(SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)));

        ComPtr<IWICBitmapEncoder> enc;
        Assert::IsTrue(SUCCEEDED(factory->CreateEncoder(container, nullptr, &enc)));
        Assert::IsTrue(SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)));

        ComPtr<IWICBitmapFrameEncode> frame;
        Assert::IsTrue(SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)));
        Assert::IsTrue(SUCCEEDED(frame->Initialize(nullptr)));
        Assert::IsTrue(SUCCEEDED(frame->SetSize(w, h)));
        WICPixelFormatGUID pf = (container == GUID_ContainerFormatGif) ? GUID_WICPixelFormat8bppIndexed : GUID_WICPixelFormat24bppBGR;
        Assert::IsTrue(SUCCEEDED(frame->SetPixelFormat(&pf)));

        if (pf == GUID_WICPixelFormat8bppIndexed)
        {
            ComPtr<IWICPalette> pal;
            Assert::IsTrue(SUCCEEDED(factory->CreatePalette(&pal)));
            WICColor colors[2] = { 0xFF000000u, 0xFF808080u };
            Assert::IsTrue(SUCCEEDED(pal->InitializeCustom(colors, 2)));
            Assert::IsTrue(SUCCEEDED(frame->SetPalette(pal.Get())));
            std::vector<BYTE> pixels(static_cast<size_t>(w) * h, 1);
            Assert::IsTrue(SUCCEEDED(frame->WritePixels(h, w, static_cast<UINT>(pixels.size()), pixels.data())));
        }
        else
        {
            const UINT stride = ((w * 3U) + 3U) & ~3U;
            std::vector<BYTE> pixels(static_cast<size_t>(stride) * h, 0x80);
            Assert::IsTrue(SUCCEEDED(frame->WritePixels(h, stride, static_cast<UINT>(pixels.size()), pixels.data())));
        }
        Assert::IsTrue(SUCCEEDED(frame->Commit()));
        Assert::IsTrue(SUCCEEDED(enc->Commit()));
    }

    std::pair<UINT, UINT> ReadImageSize(const std::wstring& path)
    {
        ComPtr<IWICImagingFactory> factory;
        Assert::IsTrue(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory2, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))));
        ComPtr<IWICBitmapDecoder> dec;
        Assert::IsTrue(SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)));
        ComPtr<IWICBitmapFrameDecode> frame;
        Assert::IsTrue(SUCCEEDED(dec->GetFrame(0, &frame)));
        UINT w = 0, h = 0;
        Assert::IsTrue(SUCCEEDED(frame->GetSize(&w, &h)));
        return { w, h };
    }
}

namespace ImageResizerUnitTests
{
    TEST_CLASS(ResizeMathTests)
    {
    public:
        TEST_METHOD(FitFillStretchAndUnitsComputeExpectedDimensions)
        {
            // Fit 2000x1000 into 1000x1000 -> 1000x500.
            ResizeSize fit{ 0, L"Fit", ResizeFit::Fit, 1000, 1000, ResizeUnit::Pixel, true };
            auto d = CalculateResizeDimensions(2000, 1000, 96, 96, fit, false, false);
            Assert::AreEqual<uint32_t>(1000, d.OutputWidth());
            Assert::AreEqual<uint32_t>(500, d.OutputHeight());
            Assert::IsFalse(d.crop.has_value());

            // Fill 2000x1000 into 500x500 -> scaled 1000x500 cropped to 500x500 @ x=250.
            ResizeSize fill{ 0, L"Fill", ResizeFit::Fill, 500, 500, ResizeUnit::Pixel, true };
            d = CalculateResizeDimensions(2000, 1000, 96, 96, fill, false, false);
            Assert::AreEqual<uint32_t>(1000, d.scaledWidth);
            Assert::AreEqual<uint32_t>(500, d.scaledHeight);
            Assert::IsTrue(d.crop.has_value());
            Assert::AreEqual<uint32_t>(250, d.crop->x);
            Assert::AreEqual<uint32_t>(500, d.crop->width);
            Assert::AreEqual<uint32_t>(500, d.crop->height);

            // Stretch 2000x1000 to 600x600.
            ResizeSize stretch{ 0, L"Stretch", ResizeFit::Stretch, 600, 600, ResizeUnit::Pixel, true };
            d = CalculateResizeDimensions(2000, 1000, 96, 96, stretch, false, false);
            Assert::AreEqual<uint32_t>(600, d.OutputWidth());
            Assert::AreEqual<uint32_t>(600, d.OutputHeight());

            // Auto height (0) preserves aspect ratio.
            ResizeSize autoH{ 0, L"AutoH", ResizeFit::Fit, 500, 0, ResizeUnit::Pixel, true };
            d = CalculateResizeDimensions(2000, 1000, 96, 96, autoH, false, false);
            Assert::AreEqual<uint32_t>(500, d.OutputWidth());
            Assert::AreEqual<uint32_t>(250, d.OutputHeight());

            // Percent 50% x 50%.
            ResizeSize pct{ 0, L"Half", ResizeFit::Fit, 50, 50, ResizeUnit::Percent, true };
            d = CalculateResizeDimensions(1200, 800, 96, 96, pct, false, false);
            Assert::AreEqual<uint32_t>(600, d.OutputWidth());
            Assert::AreEqual<uint32_t>(400, d.OutputHeight());

            // Inches at 100 DPI: 4x3 in -> 400x300.
            ResizeSize inch{ 0, L"In", ResizeFit::Stretch, 4, 3, ResizeUnit::Inch, true };
            d = CalculateResizeDimensions(800, 600, 100, 100, inch, false, false);
            Assert::AreEqual<uint32_t>(400, d.OutputWidth());
            Assert::AreEqual<uint32_t>(300, d.OutputHeight());

            // IgnoreOrientation swaps target box for portrait source.
            ResizeSize land{ 0, L"L", ResizeFit::Fit, 1920, 1080, ResizeUnit::Pixel, true };
            d = CalculateResizeDimensions(1500, 3000, 96, 96, land, true, false);
            Assert::AreEqual<uint32_t>(960, d.OutputWidth());
            Assert::AreEqual<uint32_t>(1920, d.OutputHeight());

            // ShrinkOnly prevents upscaling.
            d = CalculateResizeDimensions(400, 300, 96, 96, fit, false, true);
            Assert::IsTrue(d.noTransformNeeded);
            Assert::AreEqual<uint32_t>(400, d.OutputWidth());
            Assert::AreEqual<uint32_t>(300, d.OutputHeight());
        }

        TEST_METHOD(FilenameFormattingSanitizesAndDeduplicates)
        {
            const std::wstring stem = FormatOutputFileStem(L"%1_%2_%3x%4_%5x%6", L"photo", L"A/B:C", 1920, 1080, 1600, 900);
            Assert::AreEqual(L"photo_A_B_C_1920x1080_1600x900", stem.c_str());

            Assert::AreEqual(L"CON_", FormatOutputFileStem(L"%1", L"CON", L"S", 10, 10, 10, 10).c_str());
            Assert::AreEqual(L"nul_", FormatOutputFileStem(L"%1", L"nul", L"S", 10, 10, 10, 10).c_str());

            std::set<std::wstring> existing{ L"C:\\Out\\img.png", L"C:\\Out\\img (1).png" };
            const std::wstring unique = BuildUniqueDestinationPath(L"C:\\Out", L"img", L".png", [&existing](const std::wstring& p) {
                return existing.contains(p);
            });
            Assert::AreEqual(L"C:\\Out\\img (2).png", unique.c_str());
        }
    };

    TEST_CLASS(ResizeSettingsTests)
    {
    public:
        TEST_METHOD(JsonRoundTripPreservesUnknownKeysAndDefaults)
        {
            constexpr wchar_t kExisting[] = LR"({"customTop":123,"properties":{"unknownProp":{"value":"keep"},"imageresizer_jpegQualityLevel":{"value":77}}})";
            ImageResizerSettings s = LoadSettingsFromJson(kExisting);
            Assert::AreEqual(77, s.jpegQualityLevel);
            Assert::AreEqual(static_cast<size_t>(4), s.sizes.size());

            s.shrinkOnly = true;
            s.removeMetadata = true;
            s.fileNameFormat = L"%1-%2";
            const std::wstring serialized = SaveSettingsToJson(s, kExisting);
            Assert::IsTrue(serialized.find(L"\"customTop\":123") != std::wstring::npos);
            Assert::IsTrue(serialized.find(L"\"unknownProp\"") != std::wstring::npos);

            ImageResizerSettings reloaded = LoadSettingsFromJson(serialized);
            Assert::IsTrue(reloaded.shrinkOnly);
            Assert::IsTrue(reloaded.removeMetadata);
            Assert::AreEqual(77, reloaded.jpegQualityLevel);
            Assert::AreEqual(L"%1-%2", reloaded.fileNameFormat.c_str());
        }
    };

    TEST_CLASS(WicResizeEngineTests)
    {
    public:
        TEST_METHOD(EndToEndResizePngJpegBmpGifAndKeepDateAndReplace)
        {
            const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            struct CoGuard { bool active; ~CoGuard() { if (active) CoUninitialize(); } } guard{ SUCCEEDED(hr) };

            TempDir dir(L"ImageResizerWicTest");
            const std::wstring pngIn = (dir.path / L"test.png").wstring();
            const std::wstring jpgIn = (dir.path / L"test.jpg").wstring();
            const std::wstring bmpIn = (dir.path / L"test.bmp").wstring();
            const std::wstring gifIn = (dir.path / L"test.gif").wstring();

            WriteSolidImage(pngIn, GUID_ContainerFormatPng, 800, 400);
            WriteSolidImage(jpgIn, GUID_ContainerFormatJpeg, 800, 400);
            WriteSolidImage(bmpIn, GUID_ContainerFormatBmp, 800, 400);
            WriteSolidImage(gifIn, GUID_ContainerFormatGif, 600, 300);

            ImageResizerSettings s = ImageResizerSettings::Defaults();
            s.selectedSizeIndex = static_cast<int>(s.sizes.size()); // Custom
            s.customSize = { -1, L"HalfBox", ResizeFit::Fit, 400, 400, ResizeUnit::Pixel, true };
            s.keepDateModified = true;
            s.removeMetadata = true;

            for (const auto& file : { pngIn, jpgIn, bmpIn, gifIn })
            {
                const auto res = ResizeImageFile(file, L"", s);
                Assert::IsTrue(res.succeeded, res.errorMessage.c_str());
                const auto [ow, oh] = ReadImageSize(res.outputPath);
                Assert::AreEqual<UINT>(400, ow);
                Assert::AreEqual<UINT>(200, oh);
            }

            // Replace mode updates image in place.
            s.replace = true;
            s.customSize = { -1, L"Tiny", ResizeFit::Stretch, 100, 50, ResizeUnit::Pixel, true };
            const auto rep = ResizeImageFile(pngIn, L"", s);
            Assert::IsTrue(rep.succeeded, rep.errorMessage.c_str());
            const auto [rw, rh] = ReadImageSize(pngIn);
            Assert::AreEqual<UINT>(100, rw);
            Assert::AreEqual<UINT>(50, rh);
        }
    };
}
