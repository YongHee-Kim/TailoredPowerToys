#include "pch.h"

#include "SvgBmpWriter.h"
#include "SvgRenderEngine.h"

#include <common/SettingsAPI/settings_helpers.h>
#include <common/logger/logger.h>
#include <common/logger/logger_settings.h>

#include <cerrno>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <vector>

namespace
{
    constexpr size_t kMaxSvgFileBytes = 64u * 1024u * 1024u;

    struct LocalFreeDeleter
    {
        void operator()(wchar_t** ptr) const noexcept
        {
            if (ptr != nullptr)
            {
                LocalFree(ptr);
            }
        }
    };

    bool ParseUintArg(const wchar_t* text, uint32_t& outVal) noexcept
    {
        if (text == nullptr || *text == L'\0')
        {
            return false;
        }
        errno = 0;
        wchar_t* end = nullptr;
        const unsigned long val = std::wcstoul(text, &end, 10);
        if (errno != 0 || end == text || *end != L'\0')
        {
            return false;
        }
        outVal = static_cast<uint32_t>(val);
        return true;
    }

    bool ReadFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& outBytes)
    {
        outBytes.clear();
        std::error_code ec;
        const auto fileSize = std::filesystem::file_size(path, ec);
        if (ec || fileSize == 0 || fileSize > kMaxSvgFileBytes)
        {
            return false;
        }

        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
        {
            return false;
        }

        std::vector<char> buffer(static_cast<size_t>(fileSize));
        file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const size_t readCount = static_cast<size_t>(file.gcount());
        if (readCount == 0)
        {
            return false;
        }
        outBytes.resize(readCount);
        for (size_t i = 0; i < readCount; ++i)
        {
            outBytes[i] = static_cast<uint8_t>(buffer[i]);
        }
        return true;
    }
}

int APIENTRY wWinMain(
    _In_ HINSTANCE /*hInstance*/,
    _In_opt_ HINSTANCE /*hPrevInstance*/,
    _In_ LPWSTR /*lpCmdLine*/,
    _In_ int /*nCmdShow*/)
{
    try
    {
        std::filesystem::path logFilePath(PTSettingsHelper::get_local_low_folder_location());
        logFilePath.append(LogSettings::svgThumbLogPath);
        Logger::init(LogSettings::svgThumbLoggerName, logFilePath.wstring(), PTSettingsHelper::get_log_settings_file_location());

        int argc = 0;
        const std::unique_ptr<wchar_t*, LocalFreeDeleter> argv(CommandLineToArgvW(GetCommandLineW(), &argc));
        if (!argv || argc < 3)
        {
            Logger::error(L"Invalid command line arguments for PowerToys.SvgThumbnailProvider.");
            return 1;
        }

        const auto args = std::span<wchar_t*>(argv.get(), static_cast<size_t>(argc));
        const std::filesystem::path inputPath(args[1]);
        uint32_t requestedDim = 0;
        if (!ParseUintArg(args[2], requestedDim))
        {
            Logger::error(L"Invalid thumbnail dimension argument: {}", args[2]);
            return 1;
        }

        const uint32_t maxDim = ClampSvgMaxDim(requestedDim);

        std::vector<uint8_t> svgBytes;
        if (!ReadFileBytes(inputPath, svgBytes))
        {
            Logger::error(L"Failed to read SVG input file: {}", inputPath.wstring());
            return 1;
        }

        const SvgRenderResult rendered = RenderSvgToBgra(svgBytes, maxDim);
        if (!rendered.ok)
        {
            Logger::error(L"Failed to render SVG thumbnail '{}': {} (hr={:#x})",
                inputPath.wstring(),
                rendered.errorMessage,
                static_cast<unsigned long>(rendered.hr));
            return 1;
        }

        const std::filesystem::path outputPath = inputPath.parent_path() / (inputPath.stem().wstring() + L".bmp");
        if (!WriteSvgBmp32(
                outputPath,
                rendered.image.width,
                rendered.image.height,
                rendered.image.bgraPixels,
                rendered.image.stride))
        {
            Logger::error(L"Failed to write SVG thumbnail BMP: {}", outputPath.wstring());
            return 1;
        }

        return 0;
    }
    catch (const std::exception& ex)
    {
        Logger::error("Unhandled exception in PowerToys.SvgThumbnailProvider: {}", ex.what());
        return 1;
    }
    catch (...)
    {
        Logger::error("Unhandled unknown exception in PowerToys.SvgThumbnailProvider.");
        return 1;
    }
}
