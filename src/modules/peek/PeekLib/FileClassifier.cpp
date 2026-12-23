#include "FileClassifier.h"

#include <algorithm>
#include <array>
#include <cwctype>
#include <fstream>

namespace peek
{
    namespace
    {
        template <size_t N>
        bool ContainsExt(const std::array<std::wstring_view, N>& list, std::wstring_view ext) noexcept
        {
            for (const auto candidate : list)
            {
                if (candidate == ext)
                {
                    return true;
                }
            }
            return false;
        }

        constexpr std::array<std::wstring_view, 21> kImageExts = {
            L".png", L".jpg", L".jpeg", L".jpe", L".jfif", L".bmp", L".dib",
            L".gif", L".tif", L".tiff", L".ico", L".cur", L".webp", L".avif",
            L".heic", L".heif", L".jxr", L".wdp", L".hdp", L".tga", L".dds"
        };

        constexpr std::array<std::wstring_view, 1> kSvgExts = { L".svg" };
        constexpr std::array<std::wstring_view, 1> kPdfExts = { L".pdf" };
        constexpr std::array<std::wstring_view, 4> kMarkdownExts = { L".md", L".markdown", L".mdx", L".mkd" };

        constexpr std::array<std::wstring_view, 15> kVideoExts = {
            L".mp4", L".m4v", L".mov", L".wmv", L".avi", L".mkv", L".webm",
            L".mpg", L".mpeg", L".ts", L".mts", L".m2ts", L".asf", L".3gp", L".flv"
        };

        constexpr std::array<std::wstring_view, 10> kAudioExts = {
            L".mp3", L".wav", L".wma", L".m4a", L".aac", L".flac", L".ogg", L".opus", L".mid", L".midi"
        };

        constexpr std::array<std::wstring_view, 6> kArchiveExts = {
            L".zip", L".cbz", L".whl", L".jar", L".nupkg", L".vsix"
        };

        constexpr std::array<std::wstring_view, 4> kSqliteExts = {
            L".db", L".sqlite", L".sqlite3", L".db3"
        };

        constexpr std::array<std::wstring_view, 79> kTextCodeExts = {
            L".txt", L".log", L".json", L".jsonc", L".xml", L".xaml", L".resx",
            L".csproj", L".vcxproj", L".props", L".targets", L".filters", L".sln", L".slnx",
            L".html", L".htm", L".xhtml", L".css", L".scss", L".sass", L".less",
            L".js", L".jsx", L".ts", L".tsx", L".mjs", L".cjs",
            L".c", L".cc", L".cpp", L".cxx", L".h", L".hh", L".hpp", L".hxx", L".inl",
            L".cs", L".java", L".kt", L".kts", L".go", L".rs", L".py", L".pyw", L".rb", L".php",
            L".sh", L".bash", L".zsh", L".fish", L".ps1", L".psm1", L".psd1", L".bat", L".cmd",
            L".sql", L".yaml", L".yml", L".toml", L".ini", L".cfg", L".conf", L".env",
            L".gitignore", L".gitattributes", L".editorconfig", L".csv", L".tsv",
            L".cmake", L".rc", L".def", L".idl", L".reg", L".inf", L".asm", L".proto",
            L".graphql", L".swift", L".lua"
        };

        bool IsDriveRootPath(const std::filesystem::path& path)
        {
            const std::wstring s = path.wstring();
            if (s.size() == 2 && std::iswalpha(s[0]) && s[1] == L':')
            {
                return true;
            }
            if (s.size() == 3 && std::iswalpha(s[0]) && s[1] == L':' && (s[2] == L'\\' || s[2] == L'/'))
            {
                return true;
            }
            return false;
        }
    }

    const wchar_t* PeekKindLabel(PeekKind kind) noexcept
    {
        switch (kind)
        {
        case PeekKind::Image: return L"Image";
        case PeekKind::Svg: return L"SVG Vector";
        case PeekKind::Pdf: return L"PDF Document";
        case PeekKind::Markdown: return L"Markdown";
        case PeekKind::MediaVideo: return L"Video";
        case PeekKind::MediaAudio: return L"Audio";
        case PeekKind::Archive: return L"ZIP Archive";
        case PeekKind::Sqlite: return L"SQLite Database";
        case PeekKind::TextCode: return L"Text / Code";
        case PeekKind::Folder: return L"Folder";
        case PeekKind::Drive: return L"Drive";
        case PeekKind::Unsupported:
        default: return L"File";
        }
    }

    std::wstring NormalizedExtension(const std::filesystem::path& path)
    {
        std::wstring ext = path.extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) {
            return static_cast<wchar_t>(std::towlower(c));
        });
        return ext;
    }

    PeekKind ClassifyByExtension(const std::filesystem::path& path, bool isDirectory)
    {
        if (IsDriveRootPath(path))
        {
            return PeekKind::Drive;
        }
        if (isDirectory)
        {
            return PeekKind::Folder;
        }

        const std::wstring ext = NormalizedExtension(path);
        if (ContainsExt(kImageExts, ext)) return PeekKind::Image;
        if (ContainsExt(kSvgExts, ext)) return PeekKind::Svg;
        if (ContainsExt(kPdfExts, ext)) return PeekKind::Pdf;
        if (ContainsExt(kMarkdownExts, ext)) return PeekKind::Markdown;
        if (ContainsExt(kVideoExts, ext)) return PeekKind::MediaVideo;
        if (ContainsExt(kAudioExts, ext)) return PeekKind::MediaAudio;
        if (ContainsExt(kArchiveExts, ext)) return PeekKind::Archive;
        if (ContainsExt(kSqliteExts, ext)) return PeekKind::Sqlite;
        if (ContainsExt(kTextCodeExts, ext)) return PeekKind::TextCode;

        std::wstring name = path.filename().wstring();
        std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) {
            return static_cast<wchar_t>(std::towlower(c));
        });
        if (name == L"dockerfile" || name == L"makefile" || name == L"cmakelists.txt" ||
            name == L"license" || name == L"readme" || name == L"authors" || name == L"notice")
        {
            return PeekKind::TextCode;
        }

        return PeekKind::Unsupported;
    }

    bool LooksLikeTextContent(const char* data, size_t size) noexcept
    {
        if (size == 0)
        {
            return true;
        }
        const auto* bytes = reinterpret_cast<const unsigned char*>(data);
        if (size >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
        {
            return true;
        }
        if (size >= 2 && ((bytes[0] == 0xFF && bytes[1] == 0xFE) || (bytes[0] == 0xFE && bytes[1] == 0xFF)))
        {
            return true;
        }

        size_t controlCount = 0;
        for (size_t i = 0; i < size; ++i)
        {
            const unsigned char b = bytes[i];
            if (b == 0x00)
            {
                return false;
            }
            if (b < 0x20 && b != '\t' && b != '\r' && b != '\n' && b != '\f' && b != '\b')
            {
                ++controlCount;
            }
        }
        return (controlCount * 100) <= (size * 2);
    }

    PeekKind ClassifyFile(const std::filesystem::path& path)
    {
        if (IsDriveRootPath(path))
        {
            return PeekKind::Drive;
        }
        std::error_code ec;
        const bool isDir = std::filesystem::is_directory(path, ec);
        if (!ec && isDir)
        {
            return PeekKind::Folder;
        }

        const PeekKind byExt = ClassifyByExtension(path, false);
        if (byExt != PeekKind::Unsupported)
        {
            return byExt;
        }

        std::ifstream ifs(path, std::ios::binary);
        if (!ifs)
        {
            return PeekKind::Unsupported;
        }
        std::array<char, 4096> sample{};
        ifs.read(sample.data(), static_cast<std::streamsize>(sample.size()));
        const auto readBytes = static_cast<size_t>(ifs.gcount());
        if (readBytes == 0)
        {
            return PeekKind::TextCode;
        }
        return LooksLikeTextContent(sample.data(), readBytes) ? PeekKind::TextCode : PeekKind::Unsupported;
    }
}
