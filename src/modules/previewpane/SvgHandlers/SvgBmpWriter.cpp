#include "SvgBmpWriter.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <cstddef>
#include <limits>

namespace
{
    struct UniqueFileHandle
    {
        HANDLE handle{ INVALID_HANDLE_VALUE };

        UniqueFileHandle() noexcept = default;
        explicit UniqueFileHandle(HANDLE h) noexcept :
            handle(h)
        {
        }
        ~UniqueFileHandle() noexcept
        {
            if (handle != INVALID_HANDLE_VALUE)
            {
                CloseHandle(handle);
            }
        }
        UniqueFileHandle(const UniqueFileHandle&) = delete;
        UniqueFileHandle& operator=(const UniqueFileHandle&) = delete;
        UniqueFileHandle(UniqueFileHandle&& other) noexcept :
            handle(other.handle)
        {
            other.handle = INVALID_HANDLE_VALUE;
        }
        UniqueFileHandle& operator=(UniqueFileHandle&& other) noexcept
        {
            if (this != &other)
            {
                if (handle != INVALID_HANDLE_VALUE)
                {
                    CloseHandle(handle);
                }
                handle = other.handle;
                other.handle = INVALID_HANDLE_VALUE;
            }
            return *this;
        }

        explicit operator bool() const noexcept
        {
            return handle != INVALID_HANDLE_VALUE;
        }
    };

    bool WriteAll(HANDLE file, const void* data, DWORD byteCount) noexcept
    {
        DWORD written = 0;
        return WriteFile(file, data, byteCount, &written, nullptr) != FALSE && written == byteCount;
    }
}

bool WriteSvgBmp32(
    const std::filesystem::path& path,
    uint32_t width,
    uint32_t height,
    std::span<const uint8_t> bgraPixels,
    uint32_t stride) noexcept
{
    try
    {
        if (path.empty() || width == 0 || height == 0 || width > 16384u || height > 16384u)
        {
            return false;
        }

        const size_t rowBytes = static_cast<size_t>(width) * 4u;
        if (stride < rowBytes)
        {
            return false;
        }

        const size_t requiredBytes = static_cast<size_t>(stride) * static_cast<size_t>(height - 1u) + rowBytes;
        if (bgraPixels.size() < requiredBytes)
        {
            return false;
        }

        const uint64_t imageBytes64 = static_cast<uint64_t>(rowBytes) * static_cast<uint64_t>(height);
        constexpr uint64_t headerBytes64 = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
        if (imageBytes64 + headerBytes64 > std::numeric_limits<uint32_t>::max())
        {
            return false;
        }

        const DWORD rowBytesDword = static_cast<DWORD>(rowBytes);
        const DWORD imageBytes = static_cast<DWORD>(imageBytes64);
        const DWORD totalBytes = static_cast<DWORD>(headerBytes64 + imageBytes64);

        BITMAPFILEHEADER fileHeader{};
        fileHeader.bfType = 0x4D42; // 'BM'
        fileHeader.bfSize = totalBytes;
        fileHeader.bfOffBits = static_cast<DWORD>(headerBytes64);

        BITMAPINFOHEADER infoHeader{};
        infoHeader.biSize = sizeof(BITMAPINFOHEADER);
        infoHeader.biWidth = static_cast<LONG>(width);
        infoHeader.biHeight = static_cast<LONG>(height); // positive = bottom-up DIB
        infoHeader.biPlanes = 1;
        infoHeader.biBitCount = 32;
        infoHeader.biCompression = BI_RGB;
        infoHeader.biSizeImage = imageBytes;

        UniqueFileHandle file(CreateFileW(
            path.c_str(),
            GENERIC_WRITE,
            0,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr));
        if (!file)
        {
            return false;
        }

        if (!WriteAll(file.handle, &fileHeader, sizeof(fileHeader)) ||
            !WriteAll(file.handle, &infoHeader, sizeof(infoHeader)))
        {
            file = UniqueFileHandle{};
            std::error_code ec;
            std::filesystem::remove(path, ec);
            return false;
        }

        for (uint32_t y = height; y-- > 0;)
        {
            const size_t offset = static_cast<size_t>(y) * static_cast<size_t>(stride);
            const auto rowSpan = bgraPixels.subspan(offset, rowBytes);
            if (!WriteAll(file.handle, rowSpan.data(), rowBytesDword))
            {
                file = UniqueFileHandle{};
                std::error_code ec;
                std::filesystem::remove(path, ec);
                return false;
            }
        }

        return true;
    }
    catch (...)
    {
        return false;
    }
}
