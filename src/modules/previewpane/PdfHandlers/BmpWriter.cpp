#include "BmpWriter.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <limits>
#include <fstream>

namespace pdf_handlers
{
    bool WriteBmp32(
        const std::filesystem::path& path,
        uint32_t width,
        uint32_t height,
        const uint8_t* bgraPixels,
        uint32_t stride) noexcept
    {
        try
        {
            if (path.empty() || width == 0 || height == 0 || !bgraPixels)
            {
                return false;
            }

            if (width > static_cast<uint32_t>(std::numeric_limits<LONG>::max()) ||
                height > static_cast<uint32_t>(std::numeric_limits<LONG>::max()))
            {
                return false;
            }

            const uint64_t rowBytes64 = static_cast<uint64_t>(width) * 4ULL;
            if (rowBytes64 > std::numeric_limits<uint32_t>::max() || stride < rowBytes64)
            {
                return false;
            }

            const uint64_t imageSize64 = rowBytes64 * static_cast<uint64_t>(height);
            constexpr uint64_t kHeaderSize = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
            if (imageSize64 > std::numeric_limits<uint32_t>::max() - kHeaderSize)
            {
                return false;
            }

            const auto rowBytes = static_cast<uint32_t>(rowBytes64);
            const auto imageSize = static_cast<uint32_t>(imageSize64);

            BITMAPFILEHEADER fileHeader{};
            fileHeader.bfType = 0x4D42; // 'BM'
            fileHeader.bfOffBits = static_cast<DWORD>(kHeaderSize);
            fileHeader.bfSize = static_cast<DWORD>(kHeaderSize + imageSize);

            BITMAPINFOHEADER infoHeader{};
            infoHeader.biSize = sizeof(BITMAPINFOHEADER);
            infoHeader.biWidth = static_cast<LONG>(width);
            infoHeader.biHeight = static_cast<LONG>(height); // positive => bottom-up DIB
            infoHeader.biPlanes = 1;
            infoHeader.biBitCount = 32;
            infoHeader.biCompression = BI_RGB;
            infoHeader.biSizeImage = imageSize;

            std::ofstream file(path, std::ios::binary | std::ios::out | std::ios::trunc);
            if (!file.is_open())
            {
                return false;
            }

            file.write(reinterpret_cast<const char*>(&fileHeader), sizeof(fileHeader));
            file.write(reinterpret_cast<const char*>(&infoHeader), sizeof(infoHeader));
            if (!file.good())
            {
                return false;
            }

            // Write bottom-up rows from y = height - 1 down to 0.
            for (uint32_t row = 0; row < height; ++row)
            {
                const uint32_t srcY = height - 1 - row;
                const uint8_t* srcRow = bgraPixels + static_cast<size_t>(srcY) * stride;
                file.write(reinterpret_cast<const char*>(srcRow), static_cast<std::streamsize>(rowBytes));
                if (!file.good())
                {
                    return false;
                }
            }

            file.flush();
            return file.good();
        }
        catch (...)
        {
            return false;
        }
    }
}
