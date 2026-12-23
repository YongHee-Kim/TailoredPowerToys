#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <webp/decode.h>

#include "FileClassifier.h"
#include "ImageLoader.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace peek
{
    namespace
    {
        constexpr size_t kMaxFrames = 120;
        constexpr size_t kMaxTotalDecodedBytes = 128u * 1024u * 1024u;

        WICBitmapTransformOptions OrientationToTransform(uint16_t orientation) noexcept
        {
            switch (orientation)
            {
            case 2: return WICBitmapTransformFlipHorizontal;
            case 3: return WICBitmapTransformRotate180;
            case 4: return WICBitmapTransformFlipVertical;
            case 5: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
            case 6: return WICBitmapTransformRotate90;
            case 7: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
            case 8: return WICBitmapTransformRotate270;
            default: return WICBitmapTransformRotate0;
            }
        }

        uint16_t ReadExifOrientation(IWICBitmapFrameDecode* frame) noexcept
        {
            ComPtr<IWICMetadataQueryReader> reader;
            if (FAILED(frame->GetMetadataQueryReader(&reader)) || !reader)
            {
                return 1;
            }
            PROPVARIANT val{};
            PropVariantInit(&val);
            uint16_t orientation = 1;
            if (SUCCEEDED(reader->GetMetadataByName(L"/app1/ifd/{ushort=274}", &val)) && val.vt == VT_UI2)
            {
                orientation = val.uiVal;
            }
            else
            {
                PropVariantClear(&val);
                if (SUCCEEDED(reader->GetMetadataByName(L"System.Photo.Orientation", &val)) && val.vt == VT_UI2)
                {
                    orientation = val.uiVal;
                }
            }
            PropVariantClear(&val);
            return orientation;
        }

        uint32_t ReadGifDelayMs(IWICBitmapFrameDecode* frame) noexcept
        {
            ComPtr<IWICMetadataQueryReader> reader;
            if (FAILED(frame->GetMetadataQueryReader(&reader)) || !reader)
            {
                return 100;
            }
            PROPVARIANT val{};
            PropVariantInit(&val);
            uint32_t delayMs = 100;
            if (SUCCEEDED(reader->GetMetadataByName(L"/grctlext/Delay", &val)) && val.vt == VT_UI2)
            {
                delayMs = static_cast<uint32_t>(val.uiVal) * 10u;
                if (delayMs < 20u)
                {
                    delayMs = 100u;
                }
            }
            PropVariantClear(&val);
            return delayMs;
        }

        LoadedImage TryLoadWebpFallback(const std::filesystem::path& path, uint32_t maxDim)
        {
            LoadedImage out;
            std::ifstream ifs(path, std::ios::binary);
            if (!ifs)
            {
                out.error = L"Unable to open WebP file.";
                return out;
            }
            std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            if (bytes.empty())
            {
                out.error = L"Empty WebP file.";
                return out;
            }
            int w = 0;
            int h = 0;
            if (!WebPGetInfo(bytes.data(), bytes.size(), &w, &h) || w <= 0 || h <= 0)
            {
                out.error = L"Invalid WebP image data.";
                return out;
            }
            out.originalWidth = static_cast<uint32_t>(w);
            out.originalHeight = static_cast<uint32_t>(h);
            uint8_t* decoded = WebPDecodeRGBA(bytes.data(), bytes.size(), &w, &h);
            if (!decoded)
            {
                out.error = L"WebP decode failed.";
                return out;
            }

            ImageFrame frame;
            frame.width = static_cast<uint32_t>(w);
            frame.height = static_cast<uint32_t>(h);
            frame.delayMs = 100;
            const size_t total = static_cast<size_t>(frame.width) * frame.height * 4u;
            if (maxDim > 0 && (frame.width > maxDim || frame.height > maxDim))
            {
                const double scale = static_cast<double>(maxDim) / static_cast<double>(std::max(frame.width, frame.height));
                const uint32_t nw = std::max(1u, static_cast<uint32_t>(std::lround(frame.width * scale)));
                const uint32_t nh = std::max(1u, static_cast<uint32_t>(std::lround(frame.height * scale)));
                frame.rgbaPixels.resize(static_cast<size_t>(nw) * nh * 4u);
                for (uint32_t y = 0; y < nh; ++y)
                {
                    const uint32_t sy = std::min(frame.height - 1u, static_cast<uint32_t>(y / scale));
                    for (uint32_t x = 0; x < nw; ++x)
                    {
                        const uint32_t sx = std::min(frame.width - 1u, static_cast<uint32_t>(x / scale));
                        const uint8_t* src = decoded + (static_cast<size_t>(sy) * frame.width + sx) * 4u;
                        uint8_t* dst = frame.rgbaPixels.data() + (static_cast<size_t>(y) * nw + x) * 4u;
                        dst[0] = src[0];
                        dst[1] = src[1];
                        dst[2] = src[2];
                        dst[3] = src[3];
                    }
                }
                frame.width = nw;
                frame.height = nh;
            }
            else
            {
                frame.rgbaPixels.assign(decoded, decoded + total);
            }
            WebPFree(decoded);
            out.formatLabel = L"WebP";
            out.frames.push_back(std::move(frame));
            out.ok = true;
            return out;
        }
    }

    LoadedImage LoadImageRgba(const std::filesystem::path& path, uint32_t maxDim)
    {
        LoadedImage out;
        const std::wstring ext = NormalizedExtension(path);

        ComPtr<IWICImagingFactory> factory;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        if (FAILED(hr) || !factory)
        {
            if (ext == L".webp")
            {
                return TryLoadWebpFallback(path, maxDim);
            }
            out.error = L"WIC imaging factory unavailable.";
            return out;
        }

        ComPtr<IWICBitmapDecoder> decoder;
        hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
        if (FAILED(hr) || !decoder)
        {
            if (ext == L".webp")
            {
                return TryLoadWebpFallback(path, maxDim);
            }
            out.error = L"Unsupported or unreadable image format.";
            return out;
        }

        GUID container{};
        decoder->GetContainerFormat(&container);
        const bool isGif = (container == GUID_ContainerFormatGif);
        if (container == GUID_ContainerFormatPng) out.formatLabel = L"PNG";
        else if (container == GUID_ContainerFormatJpeg) out.formatLabel = L"JPEG";
        else if (container == GUID_ContainerFormatBmp) out.formatLabel = L"BMP";
        else if (isGif) out.formatLabel = L"GIF";
        else if (container == GUID_ContainerFormatTiff) out.formatLabel = L"TIFF";
        else if (container == GUID_ContainerFormatIco) out.formatLabel = L"ICO";
        else if (container == GUID_ContainerFormatWmp) out.formatLabel = L"JPEG XR";
        else out.formatLabel = L"Image";

        UINT frameCount = 1;
        decoder->GetFrameCount(&frameCount);
        const size_t maxFrames = isGif ? std::min<size_t>(frameCount, kMaxFrames) : 1u;
        size_t totalBytes = 0;

        for (UINT idx = 0; idx < maxFrames; ++idx)
        {
            ComPtr<IWICBitmapFrameDecode> frame;
            if (FAILED(decoder->GetFrame(idx, &frame)) || !frame)
            {
                break;
            }

            UINT w = 0;
            UINT h = 0;
            if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0)
            {
                break;
            }
            if (idx == 0)
            {
                out.originalWidth = w;
                out.originalHeight = h;
            }

            ComPtr<IWICBitmapSource> source = frame;

            const uint16_t orientation = isGif ? 1 : ReadExifOrientation(frame.Get());
            const WICBitmapTransformOptions xform = OrientationToTransform(orientation);
            if (xform != WICBitmapTransformRotate0)
            {
                ComPtr<IWICBitmapFlipRotator> rotator;
                if (SUCCEEDED(factory->CreateBitmapFlipRotator(&rotator)) &&
                    SUCCEEDED(rotator->Initialize(source.Get(), xform)))
                {
                    source = rotator;
                    source->GetSize(&w, &h);
                    if (idx == 0)
                    {
                        out.originalWidth = w;
                        out.originalHeight = h;
                    }
                }
            }

            if (maxDim > 0 && (w > maxDim || h > maxDim))
            {
                const double scale = static_cast<double>(maxDim) / static_cast<double>(std::max(w, h));
                const UINT nw = std::max(1u, static_cast<UINT>(std::lround(w * scale)));
                const UINT nh = std::max(1u, static_cast<UINT>(std::lround(h * scale)));
                ComPtr<IWICBitmapScaler> scaler;
                if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) &&
                    SUCCEEDED(scaler->Initialize(source.Get(), nw, nh, WICBitmapInterpolationModeHighQualityCubic)))
                {
                    source = scaler;
                    w = nw;
                    h = nh;
                }
            }

            ComPtr<IWICFormatConverter> converter;
            if (FAILED(factory->CreateFormatConverter(&converter)) ||
                FAILED(converter->Initialize(source.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
            {
                break;
            }

            const size_t frameBytes = static_cast<size_t>(w) * h * 4u;
            if (totalBytes + frameBytes > kMaxTotalDecodedBytes && !out.frames.empty())
            {
                break;
            }

            ImageFrame imgFrame;
            imgFrame.width = w;
            imgFrame.height = h;
            imgFrame.delayMs = isGif ? ReadGifDelayMs(frame.Get()) : 100u;
            imgFrame.rgbaPixels.resize(frameBytes);
            if (FAILED(converter->CopyPixels(nullptr, w * 4u, static_cast<UINT>(frameBytes), imgFrame.rgbaPixels.data())))
            {
                break;
            }
            totalBytes += frameBytes;
            out.frames.push_back(std::move(imgFrame));
        }

        if (out.frames.empty())
        {
            if (ext == L".webp")
            {
                return TryLoadWebpFallback(path, maxDim);
            }
            out.error = L"Failed to decode image pixels.";
            return out;
        }
        out.ok = true;
        return out;
    }
}
