#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d2d1_3.h>
#include <d2d1svg.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <span>
#include <string>
#include <vector>

struct SvgDimensions
{
    float width{ 0.0f };
    float height{ 0.0f };
};

struct SvgRenderedImage
{
    uint32_t width{ 0 };
    uint32_t height{ 0 };
    uint32_t stride{ 0 };
    std::vector<uint8_t> bgraPixels;
};

struct SvgRenderResult
{
    bool ok{ false };
    HRESULT hr{ E_FAIL };
    std::wstring errorMessage;
    SvgRenderedImage image;
};

class SvgD2DContext
{
public:
    HRESULT Initialize() noexcept;
    void Reset() noexcept;
    bool IsInitialized() const noexcept;

    ID3D11Device* GetD3DDevice() const noexcept;
    ID2D1Factory6* GetD2DFactory() const noexcept;
    ID2D1Device5* GetD2DDevice() const noexcept;
    ID2D1DeviceContext5* GetD2DDeviceContext() const noexcept;

private:
    Microsoft::WRL::ComPtr<ID3D11Device> m_d3dDevice;
    Microsoft::WRL::ComPtr<ID2D1Factory6> m_d2dFactory;
    Microsoft::WRL::ComPtr<ID2D1Device5> m_d2dDevice;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext5> m_d2dContext;
};

bool ValidateSvgMarkup(std::span<const uint8_t> svgBytes, std::span<const uint8_t>& outStrippedBytes, std::wstring& outError);
SvgDimensions ExtractSvgNaturalSize(std::span<const uint8_t> svgBytes);
uint32_t ClampSvgMaxDim(uint32_t maxDim) noexcept;
void ComputeFittedSvgSize(SvgDimensions natural, uint32_t maxDim, uint32_t& outWidth, uint32_t& outHeight) noexcept;
HRESULT CreateSvgDocumentFromBytes(
    ID2D1DeviceContext5* d2dContext,
    std::span<const uint8_t> svgBytes,
    SvgDimensions& outNaturalSize,
    Microsoft::WRL::ComPtr<ID2D1SvgDocument>& outSvgDoc,
    std::wstring& outError);
SvgRenderResult RenderSvgToBgra(std::span<const uint8_t> svgBytes, uint32_t maxDim);
