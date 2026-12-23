#pragma once

#include <cstdint>
#include <filesystem>
#include <stop_token>
#include <string>
#include <vector>

namespace peek
{
    struct DriveSummary
    {
        bool ok = false;
        std::wstring rootPath;
        std::wstring volumeLabel;
        std::wstring fileSystem;
        uint64_t totalBytes = 0;
        uint64_t freeBytes = 0;
        uint64_t usedBytes = 0;
    };

    struct FolderStats
    {
        bool ok = false;
        bool cancelled = false;
        bool truncated = false;
        uint64_t fileCount = 0;
        uint64_t folderCount = 0;
        uint64_t totalBytes = 0;
    };

    struct ThumbnailRgba
    {
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<uint8_t> rgbaPixels;
    };

    DriveSummary QueryDriveSummary(const std::filesystem::path& path);
    FolderStats ScanFolderStats(const std::filesystem::path& path, std::stop_token stopToken, size_t maxEntries = 250000);
    std::wstring QueryShellTypeName(const std::filesystem::path& path);
    ThumbnailRgba ExtractShellThumbnailRgba(const std::filesystem::path& path, uint32_t sizePx = 192);
}
