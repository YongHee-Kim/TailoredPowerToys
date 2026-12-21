#include "pch.h"

#include "IconAtlas.h"
#include "Theme.h"
#include "resource.h"

#include <common/logger/logger.h>

namespace SettingsGui
{
    bool IconAtlas::Initialize(HINSTANCE hInst, ID3D11Device* device)
    {
        Shutdown();

        if (hInst == nullptr || device == nullptr)
        {
            return false;
        }

        HRSRC resInfo = FindResourceW(hInst, MAKEINTRESOURCEW(IDR_ICONS_ATLAS_2X), RT_RCDATA);
        if (resInfo == nullptr)
        {
            Logger::error(L"Failed to find embedded icon atlas resource IDR_ICONS_ATLAS_2X");
            return false;
        }

        const DWORD byteSize = SizeofResource(hInst, resInfo);
        HGLOBAL resData = LoadResource(hInst, resInfo);
        void* locked = (resData != nullptr) ? LockResource(resData) : nullptr;
        if (byteSize == 0 || locked == nullptr)
        {
            Logger::error(L"Failed to load embedded icon atlas resource bytes");
            return false;
        }

        wil::com_ptr<IWICImagingFactory> factory;
        HRESULT hr = CoCreateInstance(
            CLSID_WICImagingFactory,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(factory.put()));
        if (FAILED(hr))
        {
            Logger::error(L"Failed to create IWICImagingFactory: HRESULT 0x{:08X}", static_cast<unsigned int>(hr));
            return false;
        }

        wil::com_ptr<IWICStream> stream;
        hr = factory->CreateStream(stream.put());
        if (FAILED(hr))
        {
            Logger::error(L"Failed to create WIC stream: HRESULT 0x{:08X}", static_cast<unsigned int>(hr));
            return false;
        }

        hr = stream->InitializeFromMemory(
            static_cast<WICInProcPointer>(locked),
            byteSize);
        if (FAILED(hr))
        {
            Logger::error(L"Failed to initialize WIC stream from memory: HRESULT 0x{:08X}", static_cast<unsigned int>(hr));
            return false;
        }

        wil::com_ptr<IWICBitmapDecoder> decoder;
        hr = factory->CreateDecoderFromStream(
            stream.get(),
            nullptr,
            WICDecodeMetadataCacheOnDemand,
            decoder.put());
        if (FAILED(hr))
        {
            Logger::error(L"Failed to decode icon atlas PNG: HRESULT 0x{:08X}", static_cast<unsigned int>(hr));
            return false;
        }

        wil::com_ptr<IWICBitmapFrameDecode> frame;
        hr = decoder->GetFrame(0, frame.put());
        if (FAILED(hr))
        {
            Logger::error(L"Failed to read icon atlas frame 0: HRESULT 0x{:08X}", static_cast<unsigned int>(hr));
            return false;
        }

        wil::com_ptr<IWICFormatConverter> converter;
        hr = factory->CreateFormatConverter(converter.put());
        if (FAILED(hr))
        {
            Logger::error(L"Failed to create WIC format converter: HRESULT 0x{:08X}", static_cast<unsigned int>(hr));
            return false;
        }

        hr = converter->Initialize(
            frame.get(),
            GUID_WICPixelFormat32bppRGBA,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeCustom);
        if (FAILED(hr))
        {
            Logger::error(L"Failed to convert icon atlas to RGBA32: HRESULT 0x{:08X}", static_cast<unsigned int>(hr));
            return false;
        }

        UINT width = 0;
        UINT height = 0;
        hr = converter->GetSize(&width, &height);
        if (FAILED(hr) || width == 0 || height == 0 || width > 4096 || height > 4096)
        {
            Logger::error(L"Invalid icon atlas dimensions: {}x{} (HRESULT 0x{:08X})", width, height, static_cast<unsigned int>(hr));
            return false;
        }

        const uint64_t stride64 = static_cast<uint64_t>(width) * 4ULL;
        const uint64_t totalBytes64 = stride64 * static_cast<uint64_t>(height);
        if (totalBytes64 == 0 || totalBytes64 > 64ULL * 1024ULL * 1024ULL)
        {
            return false;
        }

        const UINT stride = static_cast<UINT>(stride64);
        std::vector<uint8_t> pixels(static_cast<size_t>(totalBytes64));
        hr = converter->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size()), pixels.data());
        if (FAILED(hr))
        {
            Logger::error(L"Failed to copy icon atlas pixels: HRESULT 0x{:08X}", static_cast<unsigned int>(hr));
            return false;
        }

        D3D11_TEXTURE2D_DESC texDesc{};
        texDesc.Width = width;
        texDesc.Height = height;
        texDesc.MipLevels = 1;
        texDesc.ArraySize = 1;
        texDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        texDesc.SampleDesc.Count = 1;
        texDesc.SampleDesc.Quality = 0;
        texDesc.Usage = D3D11_USAGE_IMMUTABLE;
        texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA initData{};
        initData.pSysMem = pixels.data();
        initData.SysMemPitch = stride;

        wil::com_ptr<ID3D11Texture2D> texture;
        hr = device->CreateTexture2D(&texDesc, &initData, texture.put());
        if (FAILED(hr))
        {
            Logger::error(L"Failed to create icon atlas D3D11 texture: HRESULT 0x{:08X}", static_cast<unsigned int>(hr));
            return false;
        }

        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = texDesc.Format;
        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Texture2D.MostDetailedMip = 0;
        srvDesc.Texture2D.MipLevels = 1;

        hr = device->CreateShaderResourceView(texture.get(), &srvDesc, m_srv.put());
        if (FAILED(hr))
        {
            Logger::error(L"Failed to create icon atlas SRV: HRESULT 0x{:08X}", static_cast<unsigned int>(hr));
            return false;
        }

        m_width = width;
        m_height = height;
        return true;
    }

    void IconAtlas::Shutdown() noexcept
    {
        m_srv.reset();
        m_width = 0;
        m_height = 0;
    }

    void IconAtlas::DrawIcon(ImDrawList* dl, int atlasIndex, const ImVec2& pMin, const ImVec2& pMax, ImU32 tint) const
    {
        if (dl == nullptr || !m_srv || m_width == 0 || m_height == 0 || atlasIndex < 0 || atlasIndex > kMaxAtlasIndex)
        {
            return;
        }

        const int col = atlasIndex % kCols;
        const int row = atlasIndex / kCols;
        const float cellW = static_cast<float>(m_width) / static_cast<float>(kCols);
        const float cellH = static_cast<float>(m_height) / static_cast<float>(kRows);
        const float invW = 1.0f / static_cast<float>(m_width);
        const float invH = 1.0f / static_cast<float>(m_height);

        // Half-texel inset avoids neighbor-cell bleed under linear filtering.
        const ImVec2 uvMin((static_cast<float>(col) * cellW + 0.5f) * invW, (static_cast<float>(row) * cellH + 0.5f) * invH);
        const ImVec2 uvMax((static_cast<float>(col + 1) * cellW - 0.5f) * invW, (static_cast<float>(row + 1) * cellH - 0.5f) * invH);

        const ImTextureRef texRef(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(m_srv.get())));
        dl->AddImage(texRef, pMin, pMax, uvMin, uvMax, tint);
    }

    void IconAtlas::DrawModuleIcon(
        ImDrawList* dl,
        int atlasIndex,
        const IconAccentInfo& accent,
        const ImVec2& pMin,
        const ImVec2& pMax,
        bool isOn,
        bool isInstalled) const
    {
        const auto& p = Theme::GetOverseerPalette();
        const ImU32 baseTint = isInstalled
            ? (isOn ? Theme::ToU32(p.bgVoid) : Theme::ToU32(p.fgMid))
            : Theme::ToU32(p.fgMid, 0.35f);

        DrawIcon(dl, atlasIndex, pMin, pMax, baseTint);

        if (accent.atlasIndex >= 0)
        {
            const uint32_t accentRgb = isOn ? accent.colorOnRgb : accent.colorOffRgb;
            const float accentAlpha = isInstalled ? 1.0f : 0.35f;
            DrawIcon(dl, accent.atlasIndex, pMin, pMax, Theme::HexColorU32(accentRgb, accentAlpha));
        }
    }

    void IconAtlas::DrawModuleIcon(
        ImDrawList* dl,
        const ModuleDescriptor& desc,
        const ImVec2& pMin,
        const ImVec2& pMax,
        bool isOn,
        bool isInstalled) const
    {
        DrawModuleIcon(dl, desc.atlasIndex, desc.accent, pMin, pMax, isOn, isInstalled);
    }
}
