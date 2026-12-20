#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace pdf_handlers
{
    constexpr uint32_t kMinRenderDim = 16;
    constexpr uint32_t kMaxRenderDim = 4096;

    struct PdfPageSize
    {
        double width = 0.0;
        double height = 0.0;
    };

    struct PdfDocumentInfo
    {
        uint32_t pageCount = 0;
        std::vector<PdfPageSize> pageSizes;
    };

    struct FittedSize
    {
        uint32_t width = 0;
        uint32_t height = 0;
    };

    struct PreviewCliArgs
    {
        std::wstring filePath;
        HWND hwndParent = nullptr;
        uintptr_t hwndParentValue = 0;
        RECT rect{};
        bool isEmbedded = false;
        bool valid = false;
    };

    struct ThumbnailCliArgs
    {
        std::wstring filePath;
        uint32_t cx = 0;
        bool valid = false;
    };

    // Preserves aspect ratio so max(width, height) == clamped maxDim in [16, 4096].
    FittedSize ComputeFittedSize(double pageW, double pageH, uint32_t maxDim) noexcept;

    // Parses: "<filePath>" [<hwndParentHex> <left> <right> <top> <bottom>]
    // Supports standalone mode when hwndParent == 0 or omitted.
    PreviewCliArgs ParsePreviewCliArgs(std::wstring_view cmdLine);

    // Parses: "<inputPdfPath>" <cx> (clamps cx to [16, 4096]).
    ThumbnailCliArgs ParseThumbnailCliArgs(std::wstring_view cmdLine);

    // Initializes COM/WinRT MTA for the calling scope, safely handling RPC_E_CHANGED_MODE.
    class MtaApartmentScope
    {
    public:
        MtaApartmentScope() noexcept;
        ~MtaApartmentScope() noexcept;

        MtaApartmentScope(const MtaApartmentScope&) = delete;
        MtaApartmentScope& operator=(const MtaApartmentScope&) = delete;

    private:
        bool m_shouldUninitialize = false;
    };

    class PdfRenderEngine
    {
    public:
        PdfRenderEngine();
        ~PdfRenderEngine();

        PdfRenderEngine(const PdfRenderEngine&) = delete;
        PdfRenderEngine& operator=(const PdfRenderEngine&) = delete;
        PdfRenderEngine(PdfRenderEngine&&) noexcept;
        PdfRenderEngine& operator=(PdfRenderEngine&&) noexcept;

        HRESULT Open(const std::filesystem::path& filePath) noexcept;
        void Close() noexcept;

        bool IsOpen() const noexcept;
        const PdfDocumentInfo& Info() const noexcept;

        HRESULT RenderPageToBgra(
            uint32_t pageIndex,
            uint32_t targetWidth,
            uint32_t targetHeight,
            std::vector<uint8_t>& outBgraPixels,
            uint32_t& outStride,
            uint32_t& outWidth,
            uint32_t& outHeight) const noexcept;

    private:
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };
}
