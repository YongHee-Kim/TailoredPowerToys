#include "pch.h"

#include "ImageCodec.h"

namespace mwbrt
{
    namespace
    {
        constexpr size_t kMaxImageBytes = 256u * 1024u * 1024u;

        wil::com_ptr_nothrow<IWICImagingFactory> Factory()
        {
            wil::com_ptr_nothrow<IWICImagingFactory> f;
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(f.put()));
            return f;
        }

        struct ComInit
        {
            HRESULT hr;
            ComInit() noexcept : hr(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
            ~ComInit()
            {
                if (SUCCEEDED(hr))
                {
                    CoUninitialize();
                }
            }
            ComInit(const ComInit&) = delete;
            ComInit& operator=(const ComInit&) = delete;
        };
    }

    std::optional<mwb::Bytes> DibToPng(std::span<const uint8_t> dib)
    {
        if (dib.size() < sizeof(BITMAPINFOHEADER))
        {
            return std::nullopt;
        }
        BITMAPINFOHEADER bih{};
        memcpy(&bih, dib.data(), sizeof(bih));
        if (bih.biSize < sizeof(BITMAPINFOHEADER) || bih.biSize > dib.size() || bih.biWidth <= 0 || bih.biHeight == 0 || bih.biPlanes != 1)
        {
            return std::nullopt;
        }

        // Compute the offset of the pixel bits.
        size_t colorTable = 0;
        if (bih.biBitCount <= 8)
        {
            const size_t entries = bih.biClrUsed != 0 ? bih.biClrUsed : (static_cast<size_t>(1) << bih.biBitCount);
            colorTable = entries * sizeof(RGBQUAD);
        }
        else if (bih.biCompression == BI_BITFIELDS && bih.biSize == sizeof(BITMAPINFOHEADER))
        {
            colorTable = 3 * sizeof(DWORD);
        }
        const size_t bitsOffset = static_cast<size_t>(bih.biSize) + colorTable;
        if (bitsOffset > dib.size() || (bih.biCompression != BI_RGB && bih.biCompression != BI_BITFIELDS))
        {
            return std::nullopt;
        }

        const int64_t height = bih.biHeight < 0 ? -static_cast<int64_t>(bih.biHeight) : bih.biHeight;
        const int64_t stride = ((static_cast<int64_t>(bih.biWidth) * bih.biBitCount + 31) / 32) * 4;
        if (stride <= 0 || height <= 0 || static_cast<uint64_t>(stride) * static_cast<uint64_t>(height) > kMaxImageBytes ||
            bitsOffset + static_cast<size_t>(stride * height) > dib.size())
        {
            return std::nullopt;
        }

        ComInit com;
        auto factory = Factory();
        if (!factory)
        {
            return std::nullopt;
        }

        // Build an HBITMAP via a DIB section and let WIC read it (handles all bit depths/palettes).
        std::vector<uint8_t> infoBuf(bitsOffset);
        memcpy(infoBuf.data(), dib.data(), bitsOffset);
        const auto* info = reinterpret_cast<const BITMAPINFO*>(infoBuf.data());
        void* bits = nullptr;
        wil::unique_hbitmap bmp(CreateDIBSection(nullptr, info, DIB_RGB_COLORS, &bits, nullptr, 0));
        if (!bmp || bits == nullptr)
        {
            return std::nullopt;
        }
        memcpy(bits, dib.data() + bitsOffset, static_cast<size_t>(stride * height));

        const bool hasAlpha = bih.biBitCount == 32 && bih.biSize >= sizeof(BITMAPV5HEADER);
        wil::com_ptr_nothrow<IWICBitmap> wicBitmap;
        if (FAILED(factory->CreateBitmapFromHBITMAP(bmp.get(), nullptr, hasAlpha ? WICBitmapUseAlpha : WICBitmapIgnoreAlpha, wicBitmap.put())))
        {
            return std::nullopt;
        }

        wil::com_ptr_nothrow<IStream> stream;
        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, stream.put())))
        {
            return std::nullopt;
        }
        wil::com_ptr_nothrow<IWICBitmapEncoder> encoder;
        if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.put())) ||
            FAILED(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache)))
        {
            return std::nullopt;
        }
        wil::com_ptr_nothrow<IWICBitmapFrameEncode> frame;
        if (FAILED(encoder->CreateNewFrame(frame.put(), nullptr)) || FAILED(frame->Initialize(nullptr)) ||
            FAILED(frame->WriteSource(wicBitmap.get(), nullptr)) || FAILED(frame->Commit()) || FAILED(encoder->Commit()))
        {
            return std::nullopt;
        }

        HGLOBAL hg = nullptr;
        if (FAILED(GetHGlobalFromStream(stream.get(), &hg)) || hg == nullptr)
        {
            return std::nullopt;
        }
        STATSTG stat{};
        if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart > kMaxImageBytes)
        {
            return std::nullopt;
        }
        const size_t size = static_cast<size_t>(stat.cbSize.QuadPart);
        const void* p = GlobalLock(hg);
        if (p == nullptr)
        {
            return std::nullopt;
        }
        mwb::Bytes out(size);
        memcpy(out.data(), p, size);
        GlobalUnlock(hg);
        return out;
    }

    std::optional<mwb::Bytes> PngToDib(std::span<const uint8_t> png)
    {
        if (png.empty() || png.size() > kMaxImageBytes)
        {
            return std::nullopt;
        }
        ComInit com;
        auto factory = Factory();
        if (!factory)
        {
            return std::nullopt;
        }
        mwb::Bytes source(png.begin(), png.end()); // WIC wants a mutable buffer
        wil::com_ptr_nothrow<IWICStream> stream;
        if (FAILED(factory->CreateStream(stream.put())) ||
            FAILED(stream->InitializeFromMemory(source.data(), static_cast<DWORD>(source.size()))))
        {
            return std::nullopt;
        }
        wil::com_ptr_nothrow<IWICBitmapDecoder> decoder;
        if (FAILED(factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.put())))
        {
            return std::nullopt;
        }
        wil::com_ptr_nothrow<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, frame.put())))
        {
            return std::nullopt;
        }
        wil::com_ptr_nothrow<IWICFormatConverter> converter;
        if (FAILED(factory->CreateFormatConverter(converter.put())) ||
            FAILED(converter->Initialize(frame.get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        {
            return std::nullopt;
        }
        UINT width = 0;
        UINT height = 0;
        if (FAILED(converter->GetSize(&width, &height)) || width == 0 || height == 0 || width > 32768 || height > 32768)
        {
            return std::nullopt;
        }
        const uint64_t stride = static_cast<uint64_t>(width) * 4;
        const uint64_t imageSize = stride * height;
        if (imageSize > kMaxImageBytes)
        {
            return std::nullopt;
        }
        std::vector<uint8_t> pixels(static_cast<size_t>(imageSize));
        if (FAILED(converter->CopyPixels(nullptr, static_cast<UINT>(stride), static_cast<UINT>(imageSize), pixels.data())))
        {
            return std::nullopt;
        }

        BITMAPINFOHEADER bih{};
        bih.biSize = sizeof(bih);
        bih.biWidth = static_cast<LONG>(width);
        bih.biHeight = static_cast<LONG>(height); // bottom-up
        bih.biPlanes = 1;
        bih.biBitCount = 32;
        bih.biCompression = BI_RGB;
        bih.biSizeImage = static_cast<DWORD>(imageSize);

        mwb::Bytes out(sizeof(bih) + static_cast<size_t>(imageSize));
        memcpy(out.data(), &bih, sizeof(bih));
        uint8_t* dst = out.data() + sizeof(bih);
        for (UINT row = 0; row < height; ++row)
        {
            const uint8_t* src = pixels.data() + static_cast<size_t>(height - 1 - row) * static_cast<size_t>(stride);
            memcpy(dst + static_cast<size_t>(row) * static_cast<size_t>(stride), src, static_cast<size_t>(stride));
        }
        return out;
    }
}
