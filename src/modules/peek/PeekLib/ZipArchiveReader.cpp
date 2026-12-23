#include "ZipArchiveReader.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <vector>

namespace peek
{
    namespace
    {
        uint16_t ReadU16(const uint8_t* p) noexcept
        {
            return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
        }

        uint32_t ReadU32(const uint8_t* p) noexcept
        {
            return static_cast<uint32_t>(p[0]) |
                (static_cast<uint32_t>(p[1]) << 8) |
                (static_cast<uint32_t>(p[2]) << 16) |
                (static_cast<uint32_t>(p[3]) << 24);
        }

        uint64_t ReadU64(const uint8_t* p) noexcept
        {
            return static_cast<uint64_t>(ReadU32(p)) | (static_cast<uint64_t>(ReadU32(p + 4)) << 32);
        }

        constexpr uint32_t kSigEocd = 0x06054b50u;
        constexpr uint32_t kSigZip64Locator = 0x07064b50u;
        constexpr uint32_t kSigZip64Eocd = 0x06064b50u;
        constexpr uint32_t kSigCentralDir = 0x02014b50u;
    }

    ZipArchiveInfo ReadZipArchive(const std::filesystem::path& path, size_t maxEntries)
    {
        ZipArchiveInfo out;
        std::error_code ec;
        const uint64_t fileSize = std::filesystem::file_size(path, ec);
        if (ec || fileSize < 22)
        {
            out.error = L"Not a valid ZIP archive.";
            return out;
        }

        std::ifstream ifs(path, std::ios::binary);
        if (!ifs)
        {
            out.error = L"Unable to open archive.";
            return out;
        }

        const size_t tailSize = static_cast<size_t>(std::min<uint64_t>(fileSize, 65535u + 22u));
        const uint64_t tailStart = fileSize - tailSize;
        std::vector<uint8_t> tail(tailSize);
        ifs.seekg(static_cast<std::streamoff>(tailStart), std::ios::beg);
        ifs.read(reinterpret_cast<char*>(tail.data()), static_cast<std::streamsize>(tailSize));
        if (!ifs)
        {
            out.error = L"Failed to read archive trailer.";
            return out;
        }

        size_t eocdOffset = tailSize;
        for (size_t i = tailSize - 22; ; --i)
        {
            if (ReadU32(tail.data() + i) == kSigEocd)
            {
                const uint16_t commentLen = ReadU16(tail.data() + i + 20);
                if (i + 22 + commentLen == tailSize)
                {
                    eocdOffset = i;
                    break;
                }
            }
            if (i == 0) break;
        }
        if (eocdOffset == tailSize)
        {
            out.error = L"ZIP end-of-central-directory record not found.";
            return out;
        }

        const uint8_t* eocd = tail.data() + eocdOffset;
        uint64_t entryCount = ReadU16(eocd + 10);
        uint64_t cdSize = ReadU32(eocd + 12);
        uint64_t cdOffset = ReadU32(eocd + 16);

        // ZIP64 locator sits immediately before classic EOCD.
        if (eocdOffset >= 20 && ReadU32(tail.data() + eocdOffset - 20) == kSigZip64Locator)
        {
            const uint64_t z64Offset = ReadU64(tail.data() + eocdOffset - 20 + 8);
            if (z64Offset + 56 <= fileSize)
            {
                uint8_t z64[56]{};
                ifs.seekg(static_cast<std::streamoff>(z64Offset), std::ios::beg);
                ifs.read(reinterpret_cast<char*>(z64), sizeof(z64));
                if (ifs && ReadU32(z64) == kSigZip64Eocd)
                {
                    entryCount = ReadU64(z64 + 32);
                    cdSize = ReadU64(z64 + 40);
                    cdOffset = ReadU64(z64 + 48);
                }
            }
        }

        if (cdOffset > fileSize || cdSize > fileSize - cdOffset || cdSize > 128u * 1024u * 1024u)
        {
            out.error = L"ZIP central directory bounds are invalid.";
            return out;
        }

        out.totalEntries = entryCount;
        std::vector<uint8_t> cd(static_cast<size_t>(cdSize));
        if (cdSize > 0)
        {
            ifs.seekg(static_cast<std::streamoff>(cdOffset), std::ios::beg);
            ifs.read(reinterpret_cast<char*>(cd.data()), static_cast<std::streamsize>(cdSize));
            if (!ifs)
            {
                out.error = L"Failed to read ZIP central directory.";
                return out;
            }
        }

        size_t pos = 0;
        for (uint64_t idx = 0; idx < entryCount && pos + 46 <= cd.size(); ++idx)
        {
            const uint8_t* rec = cd.data() + pos;
            if (ReadU32(rec) != kSigCentralDir)
            {
                break;
            }
            const uint16_t method = ReadU16(rec + 10);
            const uint16_t modTime = ReadU16(rec + 12);
            const uint16_t modDate = ReadU16(rec + 14);
            const uint32_t crc = ReadU32(rec + 16);
            uint64_t compSize = ReadU32(rec + 20);
            uint64_t uncompSize = ReadU32(rec + 24);
            const uint16_t nameLen = ReadU16(rec + 28);
            const uint16_t extraLen = ReadU16(rec + 30);
            const uint16_t commentLen = ReadU16(rec + 32);

            const size_t totalRec = static_cast<size_t>(46u) + static_cast<size_t>(nameLen) + static_cast<size_t>(extraLen) + static_cast<size_t>(commentLen);
            if (pos + totalRec > cd.size())
            {
                break;
            }

            // Parse ZIP64 extra field (header id 0x0001) when sizes hit 0xFFFFFFFF.
            if (uncompSize == 0xFFFFFFFFu || compSize == 0xFFFFFFFFu)
            {
                size_t ex = 0;
                const uint8_t* extra = rec + static_cast<size_t>(46) + static_cast<size_t>(nameLen);
                while (ex + 4 <= extraLen)
                {
                    const uint16_t id = ReadU16(extra + ex);
                    const uint16_t sz = ReadU16(extra + ex + 2);
                    if (ex + 4 + sz > extraLen) break;
                    if (id == 0x0001u)
                    {
                        size_t off = ex + 4;
                        if (uncompSize == 0xFFFFFFFFu && off + 8 <= ex + 4 + sz)
                        {
                            uncompSize = ReadU64(extra + off);
                            off += 8;
                        }
                        if (compSize == 0xFFFFFFFFu && off + 8 <= ex + 4 + sz)
                        {
                            compSize = ReadU64(extra + off);
                        }
                        break;
                    }
                    ex += static_cast<size_t>(4) + static_cast<size_t>(sz);
                }
            }

            std::string name(reinterpret_cast<const char*>(rec + 46), static_cast<size_t>(nameLen));
            const bool isDir = (!name.empty() && (name.back() == '/' || name.back() == '\\'));

            out.totalCompressedBytes += compSize;
            out.totalUncompressedBytes += uncompSize;

            if (out.entries.size() < maxEntries)
            {
                ZipEntry e;
                e.nameUtf8 = std::move(name);
                e.compressedSize = compSize;
                e.uncompressedSize = uncompSize;
                e.crc32 = crc;
                e.method = method;
                e.modTime = modTime;
                e.modDate = modDate;
                e.isDirectory = isDir;
                out.entries.push_back(std::move(e));
            }
            else
            {
                out.truncated = true;
            }

            pos += totalRec;
        }

        std::sort(out.entries.begin(), out.entries.end(), [](const ZipEntry& a, const ZipEntry& b) {
            return a.nameUtf8 < b.nameUtf8;
        });
        out.ok = true;
        return out;
    }
}
