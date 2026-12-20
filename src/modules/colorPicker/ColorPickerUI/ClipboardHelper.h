#pragma once

#include <Windows.h>
#include <string>

namespace ColorPickerUI
{
    inline bool CopyTextToClipboard(HWND owner, const std::wstring& text) noexcept
    {
        bool opened = false;
        for (int attempt = 0; attempt < 8; ++attempt)
        {
            if (OpenClipboard(owner))
            {
                opened = true;
                break;
            }
            Sleep(15);
        }

        if (!opened)
        {
            return false;
        }

        bool success = false;
        if (EmptyClipboard())
        {
            const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
            HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
            if (hMem != nullptr)
            {
                void* dest = GlobalLock(hMem);
                if (dest != nullptr)
                {
                    memcpy(dest, text.c_str(), bytes);
                    GlobalUnlock(hMem);
                    if (SetClipboardData(CF_UNICODETEXT, hMem) != nullptr)
                    {
                        success = true;
                        hMem = nullptr; // ownership transferred to the system
                    }
                }
                if (hMem != nullptr)
                {
                    GlobalFree(hMem);
                }
            }
        }

        CloseClipboard();
        return success;
    }
}
