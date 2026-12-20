#include "SvgRenderEngine.h"

#include <dxgi1_2.h>
#include <shlwapi.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>

using Microsoft::WRL::ComPtr;

namespace
{
    constexpr uint32_t kMinSvgDim = 16u;
    constexpr uint32_t kMaxSvgDim = 4096u;
    constexpr float kDefaultSvgDim = 512.0f;
    constexpr size_t kMaxPrologScanBytes = 256u * 1024u;

    std::span<const uint8_t> StripUtf8Bom(std::span<const uint8_t> bytes) noexcept
    {
        if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
        {
            return bytes.subspan(3);
        }
        return bytes;
    }

    std::string CopyPrefixAsAsciiString(std::span<const uint8_t> bytes, size_t maxBytes)
    {
        const size_t count = std::min(bytes.size(), maxBytes);
        std::string out;
        out.reserve(count);
        for (size_t i = 0; i < count; ++i)
        {
            out.push_back(static_cast<char>(bytes[i]));
        }
        return out;
    }

    void SkipXmlWhitespace(std::string_view text, size_t& pos) noexcept
    {
        while (pos < text.size())
        {
            const unsigned char ch = static_cast<unsigned char>(text[pos]);
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n')
            {
                ++pos;
            }
            else
            {
                break;
            }
        }
    }

    bool LocateSvgOpeningTag(std::string_view text, size_t& outStart, size_t& outEnd) noexcept
    {
        size_t pos = 0;
        while (pos < text.size())
        {
            SkipXmlWhitespace(text, pos);
            if (pos >= text.size() || text[pos] != '<')
            {
                return false;
            }

            if (text.substr(pos, 5) == "<?xml" || text.substr(pos, 2) == "<?")
            {
                const size_t end = text.find("?>", pos + 2);
                if (end == std::string_view::npos)
                {
                    return false;
                }
                pos = end + 2;
                continue;
            }

            if (text.substr(pos, 4) == "<!--")
            {
                const size_t end = text.find("-->", pos + 4);
                if (end == std::string_view::npos)
                {
                    return false;
                }
                pos = end + 3;
                continue;
            }

            if (text.substr(pos, 2) == "<!")
            {
                // Skip DOCTYPE (including optional internal subset [...]) or declarations.
                size_t scan = pos + 2;
                int bracketDepth = 0;
                char quote = '\0';
                while (scan < text.size())
                {
                    const char ch = text[scan++];
                    if (quote != '\0')
                    {
                        if (ch == quote)
                        {
                            quote = '\0';
                        }
                    }
                    else if (ch == '"' || ch == '\'')
                    {
                        quote = ch;
                    }
                    else if (ch == '[')
                    {
                        ++bracketDepth;
                    }
                    else if (ch == ']' && bracketDepth > 0)
                    {
                        --bracketDepth;
                    }
                    else if (ch == '>' && bracketDepth == 0)
                    {
                        break;
                    }
                }
                if (scan > text.size() || (scan == text.size() && text.back() != '>'))
                {
                    return false;
                }
                pos = scan;
                continue;
            }

            // Root element tag.
            size_t nameStart = pos + 1;
            if (text.substr(nameStart, 3) == "svg")
            {
                const size_t afterName = nameStart + 3;
                if (afterName < text.size())
                {
                    const char next = text[afterName];
                    if (next == ' ' || next == '\t' || next == '\r' || next == '\n' || next == '>' || next == '/')
                    {
                        // Find closing '>' honoring quotes.
                        size_t scan = afterName;
                        char quote = '\0';
                        while (scan < text.size())
                        {
                            const char ch = text[scan];
                            if (quote != '\0')
                            {
                                if (ch == quote)
                                {
                                    quote = '\0';
                                }
                            }
                            else if (ch == '"' || ch == '\'')
                            {
                                quote = ch;
                            }
                            else if (ch == '>')
                            {
                                outStart = pos;
                                outEnd = scan + 1;
                                return true;
                            }
                            ++scan;
                        }
                        return false;
                    }
                }
            }

            // Non-svg root tag.
            return false;
        }
        return false;
    }

    bool ParseFloatToken(std::string_view token, float& outValue) noexcept
    {
        if (token.empty())
        {
            return false;
        }
        double val = 0.0;
        const auto res = std::from_chars(token.data(), token.data() + token.size(), val);
        if (res.ec != std::errc{} || res.ptr != token.data() + token.size() || !std::isfinite(val))
        {
            return false;
        }
        outValue = static_cast<float>(val);
        return true;
    }

    bool ParseSvgLengthPx(std::string_view raw, float& outPx) noexcept
    {
        while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front())))
        {
            raw.remove_prefix(1);
        }
        while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back())))
        {
            raw.remove_suffix(1);
        }
        if (raw.empty())
        {
            return false;
        }

        size_t numEnd = 0;
        while (numEnd < raw.size())
        {
            const char ch = raw[numEnd];
            if ((ch >= '0' && ch <= '9') || ch == '.' || ch == '+' || ch == '-' || ch == 'e' || ch == 'E')
            {
                ++numEnd;
            }
            else
            {
                break;
            }
        }
        float value = 0.0f;
        if (!ParseFloatToken(raw.substr(0, numEnd), value) || value <= 0.0f)
        {
            return false;
        }

        std::string_view unit = raw.substr(numEnd);
        while (!unit.empty() && std::isspace(static_cast<unsigned char>(unit.front())))
        {
            unit.remove_prefix(1);
        }

        std::string lowerUnit;
        lowerUnit.reserve(unit.size());
        for (const char ch : unit)
        {
            lowerUnit.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        }

        float factor = 1.0f;
        if (lowerUnit.empty() || lowerUnit == "px")
        {
            factor = 1.0f;
        }
        else if (lowerUnit == "pt")
        {
            factor = 96.0f / 72.0f;
        }
        else if (lowerUnit == "pc")
        {
            factor = 16.0f;
        }
        else if (lowerUnit == "in")
        {
            factor = 96.0f;
        }
        else if (lowerUnit == "cm")
        {
            factor = 96.0f / 2.54f;
        }
        else if (lowerUnit == "mm")
        {
            factor = 96.0f / 25.4f;
        }
        else
        {
            // Percentages, em, ex, etc. are not absolute pixel sizes.
            return false;
        }

        const float px = value * factor;
        if (!std::isfinite(px) || px <= 0.0f)
        {
            return false;
        }
        outPx = px;
        return true;
    }

    bool ParseViewBox(std::string_view raw, float& outWidth, float& outHeight) noexcept
    {
        float values[4]{};
        size_t count = 0;
        size_t pos = 0;
        while (pos < raw.size() && count < 4)
        {
            while (pos < raw.size() && (std::isspace(static_cast<unsigned char>(raw[pos])) || raw[pos] == ','))
            {
                ++pos;
            }
            const size_t start = pos;
            while (pos < raw.size() && !std::isspace(static_cast<unsigned char>(raw[pos])) && raw[pos] != ',')
            {
                ++pos;
            }
            if (pos > start)
            {
                if (!ParseFloatToken(raw.substr(start, pos - start), values[count]))
                {
                    return false;
                }
                ++count;
            }
        }
        if (count != 4 || values[2] <= 0.0f || values[3] <= 0.0f)
        {
            return false;
        }
        outWidth = values[2];
        outHeight = values[3];
        return true;
    }

    bool TryGetTagAttribute(std::string_view tag, std::string_view attrName, std::string_view& outValue) noexcept
    {
        // tag starts with "<svg" and ends with ">".
        size_t pos = 4;
        while (pos < tag.size())
        {
            SkipXmlWhitespace(tag, pos);
            if (pos >= tag.size() || tag[pos] == '>' || tag[pos] == '/')
            {
                break;
            }
            const size_t nameStart = pos;
            while (pos < tag.size() &&
                   !std::isspace(static_cast<unsigned char>(tag[pos])) &&
                   tag[pos] != '=' && tag[pos] != '>' && tag[pos] != '/')
            {
                ++pos;
            }
            const std::string_view name = tag.substr(nameStart, pos - nameStart);
            SkipXmlWhitespace(tag, pos);
            if (pos >= tag.size() || tag[pos] != '=')
            {
                continue;
            }
            ++pos; // '='
            SkipXmlWhitespace(tag, pos);
            if (pos >= tag.size() || (tag[pos] != '"' && tag[pos] != '\''))
            {
                continue;
            }
            const char quote = tag[pos++];
            const size_t valStart = pos;
            while (pos < tag.size() && tag[pos] != quote)
            {
                ++pos;
            }
            if (pos >= tag.size())
            {
                return false;
            }
            const std::string_view value = tag.substr(valStart, pos - valStart);
            ++pos; // closing quote
            if (name == attrName)
            {
                outValue = value;
                return true;
            }
        }
        return false;
    }

    HRESULT CreateD3D11DeviceWithFallback(ComPtr<ID3D11Device>& outDevice) noexcept
    {
        constexpr D3D_FEATURE_LEVEL featureLevels[] = {
            D3D_FEATURE_LEVEL_11_1,
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0,
            D3D_FEATURE_LEVEL_9_3,
            D3D_FEATURE_LEVEL_9_2,
            D3D_FEATURE_LEVEL_9_1,
        };
        constexpr UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;

        HRESULT hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            flags,
            featureLevels,
            static_cast<UINT>(std::size(featureLevels)),
            D3D11_SDK_VERSION,
            &outDevice,
            nullptr,
            nullptr);
        if (SUCCEEDED(hr))
        {
            return hr;
        }

        outDevice.Reset();
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_WARP,
            nullptr,
            flags,
            featureLevels,
            static_cast<UINT>(std::size(featureLevels)),
            D3D11_SDK_VERSION,
            &outDevice,
            nullptr,
            nullptr);
        return hr;
    }
}

HRESULT SvgD2DContext::Initialize() noexcept
{
    Reset();

    HRESULT hr = CreateD3D11DeviceWithFallback(m_d3dDevice);
    if (FAILED(hr))
    {
        Reset();
        return hr;
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    hr = m_d3dDevice.As(&dxgiDevice);
    if (FAILED(hr))
    {
        Reset();
        return hr;
    }

    D2D1_FACTORY_OPTIONS options{};
    hr = D2D1CreateFactory(
        D2D1_FACTORY_TYPE_SINGLE_THREADED,
        __uuidof(ID2D1Factory6),
        &options,
        &m_d2dFactory);
    if (FAILED(hr))
    {
        Reset();
        return hr;
    }

    hr = m_d2dFactory->CreateDevice(dxgiDevice.Get(), &m_d2dDevice);
    if (FAILED(hr))
    {
        Reset();
        return hr;
    }

    hr = m_d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m_d2dContext);
    if (FAILED(hr))
    {
        Reset();
        return hr;
    }

    return S_OK;
}

void SvgD2DContext::Reset() noexcept
{
    m_d2dContext.Reset();
    m_d2dDevice.Reset();
    m_d2dFactory.Reset();
    m_d3dDevice.Reset();
}

bool SvgD2DContext::IsInitialized() const noexcept
{
    return m_d3dDevice != nullptr && m_d2dFactory != nullptr && m_d2dDevice != nullptr && m_d2dContext != nullptr;
}

ID3D11Device* SvgD2DContext::GetD3DDevice() const noexcept
{
    return m_d3dDevice.Get();
}

ID2D1Factory6* SvgD2DContext::GetD2DFactory() const noexcept
{
    return m_d2dFactory.Get();
}

ID2D1Device5* SvgD2DContext::GetD2DDevice() const noexcept
{
    return m_d2dDevice.Get();
}

ID2D1DeviceContext5* SvgD2DContext::GetD2DDeviceContext() const noexcept
{
    return m_d2dContext.Get();
}

bool ValidateSvgMarkup(std::span<const uint8_t> svgBytes, std::span<const uint8_t>& outStrippedBytes, std::wstring& outError)
{
    outStrippedBytes = {};
    outError.clear();

    const auto stripped = StripUtf8Bom(svgBytes);
    if (stripped.empty())
    {
        outError = L"SVG input is empty.";
        return false;
    }

    // Reject obviously non-text binary NUL bytes in prefix.
    const size_t scanLen = std::min(stripped.size(), kMaxPrologScanBytes);
    for (size_t i = 0; i < scanLen; ++i)
    {
        if (stripped[i] == 0)
        {
            outError = L"SVG input contains invalid NUL bytes.";
            return false;
        }
    }

    const std::string prefix = CopyPrefixAsAsciiString(stripped, scanLen);
    size_t tagStart = 0;
    size_t tagEnd = 0;
    if (!LocateSvgOpeningTag(prefix, tagStart, tagEnd))
    {
        outError = L"Input is not a valid SVG document.";
        return false;
    }

    outStrippedBytes = stripped;
    return true;
}

SvgDimensions ExtractSvgNaturalSize(std::span<const uint8_t> svgBytes)
{
    const auto stripped = StripUtf8Bom(svgBytes);
    const std::string prefix = CopyPrefixAsAsciiString(stripped, kMaxPrologScanBytes);

    size_t tagStart = 0;
    size_t tagEnd = 0;
    if (!LocateSvgOpeningTag(prefix, tagStart, tagEnd))
    {
        return { kDefaultSvgDim, kDefaultSvgDim };
    }

    const std::string_view tag = std::string_view(prefix).substr(tagStart, tagEnd - tagStart);

    std::string_view widthAttr;
    std::string_view heightAttr;
    float attrW = 0.0f;
    float attrH = 0.0f;
    const bool hasWidth = TryGetTagAttribute(tag, "width", widthAttr) && ParseSvgLengthPx(widthAttr, attrW);
    const bool hasHeight = TryGetTagAttribute(tag, "height", heightAttr) && ParseSvgLengthPx(heightAttr, attrH);
    if (hasWidth && hasHeight)
    {
        return { attrW, attrH };
    }

    std::string_view viewBoxAttr;
    float vbW = 0.0f;
    float vbH = 0.0f;
    if (TryGetTagAttribute(tag, "viewBox", viewBoxAttr) && ParseViewBox(viewBoxAttr, vbW, vbH))
    {
        return { vbW, vbH };
    }

    return { kDefaultSvgDim, kDefaultSvgDim };
}

uint32_t ClampSvgMaxDim(uint32_t maxDim) noexcept
{
    return std::clamp(maxDim, kMinSvgDim, kMaxSvgDim);
}

void ComputeFittedSvgSize(SvgDimensions natural, uint32_t maxDim, uint32_t& outWidth, uint32_t& outHeight) noexcept
{
    const uint32_t clampedMax = ClampSvgMaxDim(maxDim);
    const double natW = (std::isfinite(natural.width) && natural.width > 0.0f) ? static_cast<double>(natural.width) : kDefaultSvgDim;
    const double natH = (std::isfinite(natural.height) && natural.height > 0.0f) ? static_cast<double>(natural.height) : kDefaultSvgDim;
    const double maxSide = std::max(natW, natH);
    const double scale = static_cast<double>(clampedMax) / maxSide;

    const long roundedW = std::lround(natW * scale);
    const long roundedH = std::lround(natH * scale);
    outWidth = std::clamp(static_cast<uint32_t>(std::max(1L, roundedW)), 1u, clampedMax);
    outHeight = std::clamp(static_cast<uint32_t>(std::max(1L, roundedH)), 1u, clampedMax);
}

HRESULT CreateSvgDocumentFromBytes(
    ID2D1DeviceContext5* d2dContext,
    std::span<const uint8_t> svgBytes,
    SvgDimensions& outNaturalSize,
    ComPtr<ID2D1SvgDocument>& outSvgDoc,
    std::wstring& outError)
{
    outSvgDoc.Reset();
    outError.clear();
    outNaturalSize = { kDefaultSvgDim, kDefaultSvgDim };

    if (d2dContext == nullptr)
    {
        outError = L"Direct2D device context is not initialized.";
        return E_INVALIDARG;
    }

    std::span<const uint8_t> cleanBytes;
    if (!ValidateSvgMarkup(svgBytes, cleanBytes, outError))
    {
        return E_INVALIDARG;
    }

    if (cleanBytes.size() > std::numeric_limits<UINT>::max())
    {
        outError = L"SVG input exceeds maximum stream size.";
        return E_INVALIDARG;
    }

    outNaturalSize = ExtractSvgNaturalSize(cleanBytes);

    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(cleanBytes.data(), static_cast<UINT>(cleanBytes.size())));
    if (!stream)
    {
        outError = L"Failed to allocate memory stream for SVG input.";
        return E_OUTOFMEMORY;
    }

    const D2D1_SIZE_F viewportSize = D2D1::SizeF(outNaturalSize.width, outNaturalSize.height);
    const HRESULT hr = d2dContext->CreateSvgDocument(stream.Get(), viewportSize, &outSvgDoc);
    if (FAILED(hr) || !outSvgDoc)
    {
        outSvgDoc.Reset();
        outError = L"Direct2D failed to parse SVG document.";
        return FAILED(hr) ? hr : E_FAIL;
    }

    return S_OK;
}

SvgRenderResult RenderSvgToBgra(std::span<const uint8_t> svgBytes, uint32_t maxDim)
{
    SvgRenderResult result;

    std::span<const uint8_t> cleanBytes;
    if (!ValidateSvgMarkup(svgBytes, cleanBytes, result.errorMessage))
    {
        result.hr = E_INVALIDARG;
        return result;
    }

    SvgD2DContext context;
    result.hr = context.Initialize();
    if (FAILED(result.hr))
    {
        result.errorMessage = L"Failed to initialize Direct3D11/Direct2D1.3 context.";
        return result;
    }

    SvgDimensions naturalSize{};
    ComPtr<ID2D1SvgDocument> svgDoc;
    result.hr = CreateSvgDocumentFromBytes(
        context.GetD2DDeviceContext(),
        cleanBytes,
        naturalSize,
        svgDoc,
        result.errorMessage);
    if (FAILED(result.hr))
    {
        return result;
    }

    uint32_t outWidth = 0;
    uint32_t outHeight = 0;
    ComputeFittedSvgSize(naturalSize, maxDim, outWidth, outHeight);

    ID2D1DeviceContext5* d2dContext = context.GetD2DDeviceContext();

    const D2D1_SIZE_U pixelSize = D2D1::SizeU(outWidth, outHeight);
    D2D1_BITMAP_PROPERTIES1 targetProps{};
    targetProps.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    targetProps.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    targetProps.dpiX = 96.0f;
    targetProps.dpiY = 96.0f;
    targetProps.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;

    ComPtr<ID2D1Bitmap1> targetBitmap;
    result.hr = d2dContext->CreateBitmap(pixelSize, nullptr, 0, &targetProps, &targetBitmap);
    if (FAILED(result.hr))
    {
        result.errorMessage = L"Failed to create Direct2D render target bitmap.";
        return result;
    }

    D2D1_BITMAP_PROPERTIES1 stagingProps = targetProps;
    stagingProps.bitmapOptions = D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;

    ComPtr<ID2D1Bitmap1> stagingBitmap;
    result.hr = d2dContext->CreateBitmap(pixelSize, nullptr, 0, &stagingProps, &stagingBitmap);
    if (FAILED(result.hr))
    {
        result.errorMessage = L"Failed to create Direct2D CPU staging bitmap.";
        return result;
    }

    const float scaleX = static_cast<float>(outWidth) / naturalSize.width;
    const float scaleY = static_cast<float>(outHeight) / naturalSize.height;

    d2dContext->SetTarget(targetBitmap.Get());
    d2dContext->BeginDraw();
    d2dContext->SetTransform(D2D1::Matrix3x2F::Identity());
    d2dContext->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    d2dContext->SetTransform(D2D1::Matrix3x2F::Scale(scaleX, scaleY));
    d2dContext->DrawSvgDocument(svgDoc.Get());
    result.hr = d2dContext->EndDraw();
    d2dContext->SetTarget(nullptr);

    if (FAILED(result.hr))
    {
        result.errorMessage = L"Failed to render SVG document.";
        return result;
    }

    result.hr = stagingBitmap->CopyFromBitmap(nullptr, targetBitmap.Get(), nullptr);
    if (FAILED(result.hr))
    {
        result.errorMessage = L"Failed to copy rendered SVG bitmap to CPU staging memory.";
        return result;
    }

    D2D1_MAPPED_RECT mapped{};
    result.hr = stagingBitmap->Map(D2D1_MAP_OPTIONS_READ, &mapped);
    if (FAILED(result.hr))
    {
        result.errorMessage = L"Failed to map CPU staging bitmap.";
        return result;
    }

    const size_t rowBytes = static_cast<size_t>(outWidth) * 4u;
    const size_t totalBytes = rowBytes * static_cast<size_t>(outHeight);
    std::vector<uint8_t> pixels(totalBytes);
    for (uint32_t y = 0; y < outHeight; ++y)
    {
        const uint8_t* srcRow = mapped.bits + static_cast<size_t>(y) * static_cast<size_t>(mapped.pitch);
        uint8_t* dstRow = pixels.data() + static_cast<size_t>(y) * rowBytes;
        std::copy_n(srcRow, rowBytes, dstRow);
    }

    const HRESULT unmapHr = stagingBitmap->Unmap();
    if (FAILED(unmapHr))
    {
        result.hr = unmapHr;
        result.errorMessage = L"Failed to unmap CPU staging bitmap.";
        return result;
    }

    result.image.width = outWidth;
    result.image.height = outHeight;
    result.image.stride = static_cast<uint32_t>(rowBytes);
    result.image.bgraPixels = std::move(pixels);
    result.ok = true;
    result.hr = S_OK;
    return result;
}
