#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace peek
{
    struct ZipEntry
    {
        std::string nameUtf8;
        uint64_t compressedSize = 0;
        uint64_t uncompressedSize = 0;
        uint32_t crc32 = 0;
        uint16_t method = 0;
        uint16_t modTime = 0;
        uint16_t modDate = 0;
        bool isDirectory = false;
    };

    struct ZipArchiveInfo
    {
        bool ok = false;
        bool truncated = false;
        uint64_t totalEntries = 0;
        uint64_t totalCompressedBytes = 0;
        uint64_t totalUncompressedBytes = 0;
        std::vector<ZipEntry> entries;
        std::wstring error;
    };

    ZipArchiveInfo ReadZipArchive(const std::filesystem::path& path, size_t maxEntries = 10000);
}
