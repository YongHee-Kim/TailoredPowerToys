#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace peek
{
    enum class PeekKind
    {
        Image,
        Svg,
        Pdf,
        Markdown,
        MediaVideo,
        MediaAudio,
        Archive,
        Sqlite,
        TextCode,
        Folder,
        Drive,
        Unsupported
    };

    const wchar_t* PeekKindLabel(PeekKind kind) noexcept;
    std::wstring NormalizedExtension(const std::filesystem::path& path);
    PeekKind ClassifyByExtension(const std::filesystem::path& path, bool isDirectory = false);
    PeekKind ClassifyFile(const std::filesystem::path& path);
    bool LooksLikeTextContent(const char* data, size_t size) noexcept;
}
