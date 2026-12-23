#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <filesystem>
#include <vector>

namespace peek
{
    struct SelectionSnapshot
    {
        std::vector<std::filesystem::path> items;
        size_t activeIndex = 0;
        HWND sourceHwnd = nullptr;
        bool isDesktop = false;
    };

    bool IsTextInputFocused(HWND foreground) noexcept;
    bool IsExplorerOrDesktopWindow(HWND hwnd) noexcept;
    SelectionSnapshot CaptureActiveSelection(HWND foreground);
}
