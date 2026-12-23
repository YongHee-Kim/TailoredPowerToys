#pragma once

// The visual identity for windows that draw with GDI. The program embeds the fonts with VisualIdentityFonts.rc.

#include "overseer.h"

namespace Overseer
{
    inline constexpr wchar_t kBodyFace[] = L"Share Tech Mono";
    inline constexpr wchar_t kDisplayFace[] = L"VT323";

    // Makes the embedded fonts available to this process. GDI picks another font when this fails.
    inline void LoadGdiFonts(HINSTANCE instance) noexcept
    {
        static const bool loaded = [instance]() noexcept {
            for (const int id : { 202, 203 })
            {
                const HRSRC info = FindResourceW(instance, MAKEINTRESOURCEW(id), RT_RCDATA);
                const HGLOBAL resource = info != nullptr ? LoadResource(instance, info) : nullptr;
                void* data = resource != nullptr ? LockResource(resource) : nullptr;
                DWORD count = 0;
                if (data != nullptr)
                {
                    AddFontMemResourceEx(data, SizeofResource(instance, info), nullptr, &count);
                }
            }
            return true;
        }();
        (void)loaded;
    }

    inline HFONT CreateGdiFont(const wchar_t* face, float logicalPixels, UINT dpi) noexcept
    {
        return CreateFontW(
            -static_cast<int>(logicalPixels * static_cast<float>(dpi) / 96.0f + 0.5f),
            0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
    }
}
