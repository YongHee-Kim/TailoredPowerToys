#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include "FolderDriveScanner.h"

#include <deque>

using Microsoft::WRL::ComPtr;

namespace peek
{
    DriveSummary QueryDriveSummary(const std::filesystem::path& path)
    {
        DriveSummary out;
        std::wstring root = path.wstring();
        if (root.size() == 2 && root[1] == L':')
        {
            root.push_back(L'\\');
        }
        out.rootPath = root;

        ULARGE_INTEGER freeAvail{};
        ULARGE_INTEGER total{};
        ULARGE_INTEGER freeTotal{};
        if (!GetDiskFreeSpaceExW(root.c_str(), &freeAvail, &total, &freeTotal))
        {
            return out;
        }
        out.totalBytes = total.QuadPart;
        out.freeBytes = freeTotal.QuadPart;
        out.usedBytes = (total.QuadPart >= freeTotal.QuadPart) ? (total.QuadPart - freeTotal.QuadPart) : 0;

        wchar_t label[MAX_PATH]{};
        wchar_t fs[64]{};
        if (GetVolumeInformationW(root.c_str(), label, ARRAYSIZE(label), nullptr, nullptr, nullptr, fs, ARRAYSIZE(fs)))
        {
            out.volumeLabel = label;
            out.fileSystem = fs;
        }
        out.ok = true;
        return out;
    }

    FolderStats ScanFolderStats(const std::filesystem::path& path, std::stop_token stopToken, size_t maxEntries)
    {
        FolderStats out;
        std::error_code ec;
        if (!std::filesystem::is_directory(path, ec))
        {
            return out;
        }

        std::deque<std::wstring> stack;
        stack.push_back(path.wstring());
        size_t visited = 0;

        while (!stack.empty())
        {
            if (stopToken.stop_requested())
            {
                out.cancelled = true;
                return out;
            }
            const std::wstring current = std::move(stack.front());
            stack.pop_front();

            std::wstring pattern = current;
            if (!pattern.empty() && pattern.back() != L'\\' && pattern.back() != L'/')
            {
                pattern.push_back(L'\\');
            }
            pattern.push_back(L'*');

            WIN32_FIND_DATAW fd{};
            HANDLE hFind = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
            if (hFind == INVALID_HANDLE_VALUE)
            {
                continue;
            }

            do
            {
                if (stopToken.stop_requested())
                {
                    FindClose(hFind);
                    out.cancelled = true;
                    return out;
                }
                if ((fd.cFileName[0] == L'.' && fd.cFileName[1] == L'\0') ||
                    (fd.cFileName[0] == L'.' && fd.cFileName[1] == L'.' && fd.cFileName[2] == L'\0'))
                {
                    continue;
                }
                if (++visited > maxEntries)
                {
                    FindClose(hFind);
                    out.truncated = true;
                    out.ok = true;
                    return out;
                }

                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                {
                    ++out.folderCount;
                    // Avoid reparse-point cycles.
                    if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0)
                    {
                        std::wstring child = current;
                        if (!child.empty() && child.back() != L'\\' && child.back() != L'/')
                        {
                            child.push_back(L'\\');
                        }
                        child.append(fd.cFileName);
                        stack.push_back(std::move(child));
                    }
                }
                else
                {
                    ++out.fileCount;
                    const uint64_t sz = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
                    out.totalBytes += sz;
                }
            } while (FindNextFileW(hFind, &fd));

            FindClose(hFind);
        }

        out.ok = true;
        return out;
    }

    std::wstring QueryShellTypeName(const std::filesystem::path& path)
    {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_TYPENAME))
        {
            return sfi.szTypeName;
        }
        return {};
    }

    ThumbnailRgba ExtractShellThumbnailRgba(const std::filesystem::path& path, uint32_t sizePx)
    {
        ThumbnailRgba out;
        ComPtr<IShellItemImageFactory> factory;
        if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&factory))) || !factory)
        {
            return out;
        }
        SIZE sz{ static_cast<LONG>(sizePx), static_cast<LONG>(sizePx) };
        HBITMAP hbmp = nullptr;
        if (FAILED(factory->GetImage(sz, SIIGBF_BIGGERSIZEOK | SIIGBF_RESIZETOFIT, &hbmp)) || !hbmp)
        {
            return out;
        }

        BITMAP bm{};
        if (GetObjectW(hbmp, sizeof(bm), &bm) && bm.bmWidth > 0 && bm.bmHeight > 0)
        {
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = bm.bmWidth;
            bmi.bmiHeader.biHeight = -bm.bmHeight; // top-down
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            out.width = static_cast<uint32_t>(bm.bmWidth);
            out.height = static_cast<uint32_t>(bm.bmHeight);
            out.rgbaPixels.resize(static_cast<size_t>(out.width) * out.height * 4u);

            HDC hdc = GetDC(nullptr);
            const int lines = GetDIBits(hdc, hbmp, 0, static_cast<UINT>(bm.bmHeight), out.rgbaPixels.data(), &bmi, DIB_RGB_COLORS);
            ReleaseDC(nullptr, hdc);
            if (lines > 0)
            {
                // Convert BGRA -> RGBA.
                bool anyAlpha = false;
                for (size_t i = 0; i < out.rgbaPixels.size(); i += 4)
                {
                    std::swap(out.rgbaPixels[i], out.rgbaPixels[i + 2]);
                    if (out.rgbaPixels[i + 3] != 0) anyAlpha = true;
                }
                if (!anyAlpha)
                {
                    for (size_t i = 3; i < out.rgbaPixels.size(); i += 4)
                    {
                        out.rgbaPixels[i] = 255;
                    }
                }
            }
            else
            {
                out.width = 0;
                out.height = 0;
                out.rgbaPixels.clear();
            }
        }
        DeleteObject(hbmp);
        return out;
    }
}
