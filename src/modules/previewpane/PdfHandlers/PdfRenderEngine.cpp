#include "PdfRenderEngine.h"

#include <objbase.h>
#include <objidl.h>
#include <shcore.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <wil/com.h>
#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <limits>
#include <thread>

namespace pdf_handlers
{
    namespace
    {
        std::vector<std::wstring> SplitCommandLine(std::wstring_view cmdLine)
        {
            std::vector<std::wstring> tokens;
            size_t i = 0;
            const size_t n = cmdLine.size();

            while (i < n)
            {
                while (i < n && std::iswspace(cmdLine[i]))
                {
                    ++i;
                }
                if (i >= n)
                {
                    break;
                }

                std::wstring token;
                if (cmdLine[i] == L'"')
                {
                    ++i;
                    while (i < n && cmdLine[i] != L'"')
                    {
                        token.push_back(cmdLine[i++]);
                    }
                    if (i < n && cmdLine[i] == L'"')
                    {
                        ++i;
                    }
                }
                else
                {
                    while (i < n && !std::iswspace(cmdLine[i]))
                    {
                        token.push_back(cmdLine[i++]);
                    }
                }

                tokens.push_back(std::move(token));
            }

            return tokens;
        }

        bool ParseHexUintPtr(std::wstring_view text, uintptr_t& outValue) noexcept
        {
            if (text.empty())
            {
                return false;
            }

            if (text.size() >= 2 && text[0] == L'0' && (text[1] == L'x' || text[1] == L'X'))
            {
                text.remove_prefix(2);
            }

            if (text.empty())
            {
                return false;
            }

            for (wchar_t ch : text)
            {
                if (!std::iswxdigit(ch))
                {
                    return false;
                }
            }

            std::wstring nullTerminated(text);
            wchar_t* end = nullptr;
            errno = 0;
            const unsigned long long parsed = std::wcstoull(nullTerminated.c_str(), &end, 16);
            if (errno == ERANGE || end == nullTerminated.c_str() || *end != L'\0')
            {
                return false;
            }

            if constexpr (sizeof(uintptr_t) < sizeof(unsigned long long))
            {
                if (parsed > std::numeric_limits<uintptr_t>::max())
                {
                    return false;
                }
            }

            outValue = static_cast<uintptr_t>(parsed);
            return true;
        }

        bool ParseLong(std::wstring_view text, LONG& outValue) noexcept
        {
            if (text.empty())
            {
                return false;
            }

            size_t start = 0;
            if (text[0] == L'-' || text[0] == L'+')
            {
                start = 1;
            }
            if (start >= text.size())
            {
                return false;
            }

            for (size_t i = start; i < text.size(); ++i)
            {
                if (!std::iswdigit(text[i]))
                {
                    return false;
                }
            }

            std::wstring nullTerminated(text);
            wchar_t* end = nullptr;
            errno = 0;
            const long parsed = std::wcstol(nullTerminated.c_str(), &end, 10);
            if (errno == ERANGE || end == nullTerminated.c_str() || *end != L'\0')
            {
                return false;
            }

            outValue = static_cast<LONG>(parsed);
            return true;
        }

        bool ParseUint32(std::wstring_view text, uint32_t& outValue) noexcept
        {
            if (text.empty())
            {
                return false;
            }

            for (wchar_t ch : text)
            {
                if (!std::iswdigit(ch))
                {
                    return false;
                }
            }

            std::wstring nullTerminated(text);
            wchar_t* end = nullptr;
            errno = 0;
            const unsigned long parsed = std::wcstoul(nullTerminated.c_str(), &end, 10);
            if (errno == ERANGE || end == nullTerminated.c_str() || *end != L'\0')
            {
                return false;
            }

            outValue = static_cast<uint32_t>(parsed);
            return true;
        }

        // Executes an async WinRT operation inside an MTA thread so callers on STA
        // threads (e.g., MSTest or Explorer shell threads) never deadlock or hit
        // C++/WinRT STA blocking asserts.
        template<typename Fn>
        HRESULT RunInMta(Fn&& fn) noexcept
        {
            APTTYPE aptType{};
            APTTYPEQUALIFIER aptQualifier{};
            const HRESULT aptHr = CoGetApartmentType(&aptType, &aptQualifier);
            if (aptHr == S_OK && (aptType == APTTYPE_STA || aptType == APTTYPE_MAINSTA))
            {
                HRESULT workerHr = E_FAIL;
                try
                {
                    std::thread worker([&workerHr, &fn]() noexcept {
                        MtaApartmentScope apartment;
                        try
                        {
                            workerHr = fn();
                        }
                        catch (winrt::hresult_error const& e)
                        {
                            workerHr = e.code();
                        }
                        catch (...)
                        {
                            workerHr = E_FAIL;
                        }
                    });
                    worker.join();
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
                return workerHr;
            }

            MtaApartmentScope apartment;
            try
            {
                return fn();
            }
            catch (winrt::hresult_error const& e)
            {
                return e.code();
            }
            catch (...)
            {
                return E_FAIL;
            }
        }
    }

    MtaApartmentScope::MtaApartmentScope() noexcept
    {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (hr == S_OK || hr == S_FALSE)
        {
            m_shouldUninitialize = true;
        }
        // RPC_E_CHANGED_MODE means the current thread already initialized an apartment;
        // leave it untouched and do not call CoUninitialize().
    }

    MtaApartmentScope::~MtaApartmentScope() noexcept
    {
        if (m_shouldUninitialize)
        {
            CoUninitialize();
        }
    }

    FittedSize ComputeFittedSize(double pageW, double pageH, uint32_t maxDim) noexcept
    {
        const uint32_t clampedMax = std::clamp(maxDim, kMinRenderDim, kMaxRenderDim);
        if (!std::isfinite(pageW) || !std::isfinite(pageH) || pageW <= 0.0 || pageH <= 0.0)
        {
            return { clampedMax, clampedMax };
        }

        if (pageW >= pageH)
        {
            const double scaledH = pageH * (static_cast<double>(clampedMax) / pageW);
            const auto h = static_cast<uint32_t>(std::clamp<long long>(std::llround(scaledH), 1LL, clampedMax));
            return { clampedMax, h };
        }

        const double scaledW = pageW * (static_cast<double>(clampedMax) / pageH);
        const auto w = static_cast<uint32_t>(std::clamp<long long>(std::llround(scaledW), 1LL, clampedMax));
        return { w, clampedMax };
    }

    PreviewCliArgs ParsePreviewCliArgs(std::wstring_view cmdLine)
    {
        PreviewCliArgs result;
        const auto tokens = SplitCommandLine(cmdLine);
        if (tokens.empty() || tokens[0].empty())
        {
            return result;
        }

        result.filePath = tokens[0];

        if (tokens.size() == 1)
        {
            result.valid = true;
            return result;
        }

        if (tokens.size() == 2)
        {
            uintptr_t hwndVal = 0;
            if (!ParseHexUintPtr(tokens[1], hwndVal) || hwndVal != 0)
            {
                return {};
            }
            result.valid = true;
            return result;
        }

        if (tokens.size() == 6)
        {
            uintptr_t hwndVal = 0;
            LONG left = 0;
            LONG right = 0;
            LONG top = 0;
            LONG bottom = 0;

            if (!ParseHexUintPtr(tokens[1], hwndVal) ||
                !ParseLong(tokens[2], left) ||
                !ParseLong(tokens[3], right) ||
                !ParseLong(tokens[4], top) ||
                !ParseLong(tokens[5], bottom))
            {
                return {};
            }

            result.hwndParentValue = hwndVal;
            result.hwndParent = reinterpret_cast<HWND>(hwndVal);
            result.rect = RECT{ left, top, right, bottom };
            result.isEmbedded = (hwndVal != 0);
            result.valid = true;
            return result;
        }

        return {};
    }

    ThumbnailCliArgs ParseThumbnailCliArgs(std::wstring_view cmdLine)
    {
        ThumbnailCliArgs result;
        const auto tokens = SplitCommandLine(cmdLine);
        if (tokens.size() != 2 || tokens[0].empty())
        {
            return result;
        }

        uint32_t cx = 0;
        if (!ParseUint32(tokens[1], cx))
        {
            return result;
        }

        result.filePath = tokens[0];
        result.cx = std::clamp(cx, kMinRenderDim, kMaxRenderDim);
        result.valid = true;
        return result;
    }

    struct PdfRenderEngine::Impl
    {
        winrt::Windows::Storage::Streams::IRandomAccessStream stream{ nullptr };
        winrt::Windows::Data::Pdf::PdfDocument document{ nullptr };
        PdfDocumentInfo info;
    };

    PdfRenderEngine::PdfRenderEngine() :
        m_impl(std::make_unique<Impl>())
    {
    }

    PdfRenderEngine::~PdfRenderEngine()
    {
        Close();
    }

    PdfRenderEngine::PdfRenderEngine(PdfRenderEngine&&) noexcept = default;
    PdfRenderEngine& PdfRenderEngine::operator=(PdfRenderEngine&&) noexcept = default;

    void PdfRenderEngine::Close() noexcept
    {
        if (!m_impl)
        {
            return;
        }

        if (m_impl->document || m_impl->stream)
        {
            (void)RunInMta([this]() -> HRESULT {
                m_impl->document = nullptr;
                m_impl->stream = nullptr;
                return S_OK;
            });
        }
        m_impl->info = {};
    }

    HRESULT PdfRenderEngine::Open(const std::filesystem::path& filePath) noexcept
    {
        Close();

        if (!m_impl)
        {
            return E_OUTOFMEMORY;
        }

        if (filePath.empty())
        {
            return E_INVALIDARG;
        }

        return RunInMta([this, &filePath]() -> HRESULT {
            wil::com_ptr_nothrow<IStream> fileStream;
            HRESULT hr = SHCreateStreamOnFileEx(
                filePath.c_str(),
                STGM_READ | STGM_SHARE_DENY_NONE,
                FILE_ATTRIBUTE_NORMAL,
                FALSE,
                nullptr,
                fileStream.put());
            if (FAILED(hr))
            {
                return hr;
            }

            STATSTG stat{};
            hr = fileStream->Stat(&stat, STATFLAG_NONAME);
            if (FAILED(hr))
            {
                return hr;
            }
            if (stat.cbSize.QuadPart == 0)
            {
                return E_FAIL;
            }

            winrt::Windows::Storage::Streams::IRandomAccessStream randomAccessStream{ nullptr };
            hr = CreateRandomAccessStreamOverStream(
                fileStream.get(),
                BSOS_DEFAULT,
                winrt::guid_of<winrt::Windows::Storage::Streams::IRandomAccessStream>(),
                winrt::put_abi(randomAccessStream));
            if (FAILED(hr))
            {
                return hr;
            }

            auto document = winrt::Windows::Data::Pdf::PdfDocument::LoadFromStreamAsync(randomAccessStream).get();
            if (!document)
            {
                return E_FAIL;
            }

            const uint32_t pageCount = document.PageCount();
            if (pageCount == 0)
            {
                return E_FAIL;
            }

            PdfDocumentInfo info;
            info.pageCount = pageCount;
            info.pageSizes.reserve(pageCount);

            for (uint32_t i = 0; i < pageCount; ++i)
            {
                auto page = document.GetPage(i);
                const auto size = page.Size();
                info.pageSizes.push_back({ static_cast<double>(size.Width), static_cast<double>(size.Height) });
            }

            m_impl->stream = std::move(randomAccessStream);
            m_impl->document = std::move(document);
            m_impl->info = std::move(info);
            return S_OK;
        });
    }

    bool PdfRenderEngine::IsOpen() const noexcept
    {
        return m_impl && static_cast<bool>(m_impl->document);
    }

    const PdfDocumentInfo& PdfRenderEngine::Info() const noexcept
    {
        static const PdfDocumentInfo kEmptyInfo{};
        return m_impl ? m_impl->info : kEmptyInfo;
    }

    HRESULT PdfRenderEngine::RenderPageToBgra(
        uint32_t pageIndex,
        uint32_t targetWidth,
        uint32_t targetHeight,
        std::vector<uint8_t>& outBgraPixels,
        uint32_t& outStride,
        uint32_t& outWidth,
        uint32_t& outHeight) const noexcept
    {
        outBgraPixels.clear();
        outStride = 0;
        outWidth = 0;
        outHeight = 0;

        if (!IsOpen() || pageIndex >= m_impl->info.pageCount)
        {
            return E_INVALIDARG;
        }

        if (targetWidth == 0 || targetHeight == 0 || targetWidth > kMaxRenderDim || targetHeight > kMaxRenderDim)
        {
            return E_INVALIDARG;
        }

        return RunInMta([this, pageIndex, targetWidth, targetHeight, &outBgraPixels, &outStride, &outWidth, &outHeight]() -> HRESULT {
            auto page = m_impl->document.GetPage(pageIndex);

            winrt::Windows::Data::Pdf::PdfPageRenderOptions options;
            options.DestinationWidth(targetWidth);
            options.DestinationHeight(targetHeight);
            options.BackgroundColor(winrt::Windows::UI::Color{ 255, 255, 255, 255 });
            options.BitmapEncoderId(winrt::Windows::Graphics::Imaging::BitmapEncoder::PngEncoderId());

            winrt::Windows::Storage::Streams::InMemoryRandomAccessStream renderedStream;
            page.RenderToStreamAsync(renderedStream, options).get();
            renderedStream.Seek(0);

            wil::com_ptr_nothrow<IStream> comStream;
            HRESULT hr = CreateStreamOverRandomAccessStream(
                winrt::get_unknown(renderedStream),
                IID_PPV_ARGS(comStream.put()));
            if (FAILED(hr))
            {
                return hr;
            }

            wil::com_ptr_nothrow<IWICImagingFactory> wicFactory;
            hr = CoCreateInstance(
                CLSID_WICImagingFactory,
                nullptr,
                CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(wicFactory.put()));
            if (FAILED(hr))
            {
                return hr;
            }

            wil::com_ptr_nothrow<IWICBitmapDecoder> decoder;
            hr = wicFactory->CreateDecoderFromStream(
                comStream.get(),
                nullptr,
                WICDecodeMetadataCacheOnDemand,
                decoder.put());
            if (FAILED(hr))
            {
                return hr;
            }

            wil::com_ptr_nothrow<IWICBitmapFrameDecode> frame;
            hr = decoder->GetFrame(0, frame.put());
            if (FAILED(hr))
            {
                return hr;
            }

            UINT frameW = 0;
            UINT frameH = 0;
            hr = frame->GetSize(&frameW, &frameH);
            if (FAILED(hr) || frameW == 0 || frameH == 0)
            {
                return FAILED(hr) ? hr : E_FAIL;
            }

            // Windows.Data.Pdf treats DestinationWidth/DestinationHeight as DIPs and scales
            // by the process logical DPI (e.g. 125% -> 160x80 for 128x64). Normalize back to
            // exact requested pixel dimensions via WIC scaler so callers always get crisp 1:1 pixels.
            wil::com_ptr_nothrow<IWICBitmapSource> bitmapSource = frame;
            if (frameW != targetWidth || frameH != targetHeight)
            {
                wil::com_ptr_nothrow<IWICBitmapScaler> scaler;
                hr = wicFactory->CreateBitmapScaler(scaler.put());
                if (FAILED(hr))
                {
                    return hr;
                }

                hr = scaler->Initialize(
                    frame.get(),
                    targetWidth,
                    targetHeight,
                    WICBitmapInterpolationModeFant);
                if (FAILED(hr))
                {
                    return hr;
                }

                bitmapSource = scaler;
            }

            wil::com_ptr_nothrow<IWICFormatConverter> converter;
            hr = wicFactory->CreateFormatConverter(converter.put());
            if (FAILED(hr))
            {
                return hr;
            }

            hr = converter->Initialize(
                bitmapSource.get(),
                GUID_WICPixelFormat32bppBGRA,
                WICBitmapDitherTypeNone,
                nullptr,
                0.0,
                WICBitmapPaletteTypeCustom);
            if (FAILED(hr))
            {
                return hr;
            }

            UINT w = 0;
            UINT h = 0;
            hr = converter->GetSize(&w, &h);
            if (FAILED(hr) || w == 0 || h == 0)
            {
                return FAILED(hr) ? hr : E_FAIL;
            }

            const uint64_t stride64 = static_cast<uint64_t>(w) * 4ULL;
            const uint64_t bufferSize64 = stride64 * static_cast<uint64_t>(h);
            if (bufferSize64 > std::numeric_limits<UINT>::max())
            {
                return E_OUTOFMEMORY;
            }

            std::vector<uint8_t> pixels(static_cast<size_t>(bufferSize64));
            hr = converter->CopyPixels(
                nullptr,
                static_cast<UINT>(stride64),
                static_cast<UINT>(bufferSize64),
                pixels.data());
            if (FAILED(hr))
            {
                return hr;
            }

            // Guarantee opaque alpha (white paper backdrop).
            for (size_t i = 3; i < pixels.size(); i += 4)
            {
                pixels[i] = 255;
            }

            outBgraPixels = std::move(pixels);
            outStride = static_cast<uint32_t>(stride64);
            outWidth = static_cast<uint32_t>(w);
            outHeight = static_cast<uint32_t>(h);
            return S_OK;
        });
    }
}
