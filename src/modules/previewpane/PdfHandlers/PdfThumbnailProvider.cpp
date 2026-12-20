#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <common/logger/logger.h>
#include <common/logger/logger_settings.h>
#include <common/SettingsAPI/settings_helpers.h>

#include "BmpWriter.h"
#include "PdfRenderEngine.h"

#include <cstdint>
#include <filesystem>
#include <vector>

int APIENTRY wWinMain(HINSTANCE /*hInstance*/, HINSTANCE /*hPrevInstance*/, LPWSTR lpCmdLine, int /*nCmdShow*/)
{
    pdf_handlers::MtaApartmentScope apartment;

    std::filesystem::path logFilePath(PTSettingsHelper::get_local_low_folder_location());
    logFilePath.append(LogSettings::pdfThumbLogPath);
    Logger::init(LogSettings::pdfThumbLoggerName, logFilePath.wstring(), PTSettingsHelper::get_log_settings_file_location());

    const auto args = pdf_handlers::ParseThumbnailCliArgs(lpCmdLine ? lpCmdLine : L"");
    if (!args.valid)
    {
        Logger::error(L"Invalid command line arguments for PdfThumbnailProvider.");
        return 1;
    }

    pdf_handlers::PdfRenderEngine engine;
    const HRESULT openHr = engine.Open(args.filePath);
    if (FAILED(openHr) || engine.Info().pageCount == 0)
    {
        Logger::error(L"Failed to open PDF '{}' for thumbnail (HRESULT 0x{:08X})", args.filePath, static_cast<uint32_t>(openHr));
        return 1;
    }

    const auto& pageSize = engine.Info().pageSizes[0];
    const auto fitted = pdf_handlers::ComputeFittedSize(pageSize.width, pageSize.height, args.cx);

    std::vector<uint8_t> pixels;
    uint32_t stride = 0;
    uint32_t outW = 0;
    uint32_t outH = 0;
    const HRESULT renderHr = engine.RenderPageToBgra(0, fitted.width, fitted.height, pixels, stride, outW, outH);
    if (FAILED(renderHr) || pixels.empty() || outW == 0 || outH == 0)
    {
        Logger::error(L"Failed to render page 0 of '{}' for thumbnail (HRESULT 0x{:08X})", args.filePath, static_cast<uint32_t>(renderHr));
        return 1;
    }

    std::filesystem::path outputPath(args.filePath);
    outputPath.replace_extension(L".bmp");

    if (!pdf_handlers::WriteBmp32(outputPath, outW, outH, pixels.data(), stride))
    {
        Logger::error(L"Failed to write thumbnail BMP '{}'", outputPath.wstring());
        return 1;
    }

    return 0;
}
