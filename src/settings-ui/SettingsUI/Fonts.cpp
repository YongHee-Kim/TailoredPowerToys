#include "pch.h"

#include "Fonts.h"
#include "resource.h"

#include <common/logger/logger.h>
#include <limits>

namespace SettingsGui
{
    namespace
    {
        struct ResourceView
        {
            void* data = nullptr;
            int size = 0;
        };

        ResourceView LoadRcDataResource(HINSTANCE hInst, UINT resourceId) noexcept
        {
            HRSRC resInfo = FindResourceW(hInst, MAKEINTRESOURCEW(resourceId), RT_RCDATA);
            if (resInfo == nullptr)
            {
                return {};
            }

            const DWORD byteSize = SizeofResource(hInst, resInfo);
            if (byteSize == 0 || byteSize > static_cast<DWORD>(std::numeric_limits<int>::max()))
            {
                return {};
            }

            HGLOBAL resData = LoadResource(hInst, resInfo);
            if (resData == nullptr)
            {
                return {};
            }

            void* locked = LockResource(resData);
            if (locked == nullptr)
            {
                return {};
            }

            return ResourceView{ locked, static_cast<int>(byteSize) };
        }

        bool FileExistsAnsi(const char* path) noexcept
        {
            const DWORD attrs = GetFileAttributesA(path);
            return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
        }

        void MergeFallbackSystemFonts(ImFontAtlas* atlas, float baseSize)
        {
            constexpr const char* kFallbackPaths[] = {
                "C:\\Windows\\Fonts\\segoeui.ttf",
                "C:\\Windows\\Fonts\\malgun.ttf"
            };

            for (const char* path : kFallbackPaths)
            {
                if (!FileExistsAnsi(path))
                {
                    continue;
                }

                ImFontConfig mergeCfg;
                mergeCfg.MergeMode = true;
                mergeCfg.PixelSnapH = true;
                if (atlas->AddFontFromFileTTF(path, baseSize, &mergeCfg) == nullptr)
                {
                    Logger::warn("Failed to merge fallback font {}", path);
                }
            }
        }
    }

    bool AppFonts::LoadEmbeddedFonts(HINSTANCE hInst)
    {
        ImGuiIO& io = ImGui::GetIO();
        ImFontAtlas* atlas = io.Fonts;
        atlas->Clear();

        // Body font: Share Tech Mono (embedded RCDATA, never owned by ImGui atlas).
        const ResourceView shareTech = LoadRcDataResource(hInst, IDR_FONT_SHARE_TECH_MONO);
        if (shareTech.data != nullptr && shareTech.size > 0)
        {
            ImFontConfig cfg;
            cfg.FontDataOwnedByAtlas = false;
            cfg.OversampleH = 2;
            cfg.OversampleV = 2;
            cfg.PixelSnapH = false;
            bodyFont = atlas->AddFontFromMemoryTTF(
                shareTech.data,
                shareTech.size,
                kBodyBaseSize,
                &cfg);
            if (bodyFont != nullptr)
            {
                MergeFallbackSystemFonts(atlas, kBodyBaseSize);
            }
        }

        if (bodyFont == nullptr)
        {
            Logger::warn("Embedded ShareTechMono-Regular.ttf unavailable; falling back to Segoe UI / default.");
            constexpr const char* kSegoePath = "C:\\Windows\\Fonts\\segoeui.ttf";
            if (FileExistsAnsi(kSegoePath))
            {
                bodyFont = atlas->AddFontFromFileTTF(kSegoePath, kBodyBaseSize);
                if (bodyFont != nullptr && FileExistsAnsi("C:\\Windows\\Fonts\\malgun.ttf"))
                {
                    ImFontConfig mergeCfg;
                    mergeCfg.MergeMode = true;
                    atlas->AddFontFromFileTTF("C:\\Windows\\Fonts\\malgun.ttf", kBodyBaseSize, &mergeCfg);
                }
            }
            if (bodyFont == nullptr)
            {
                bodyFont = atlas->AddFontDefault();
            }
        }

        // Display font: VT323 (embedded RCDATA, never owned by ImGui atlas).
        const ResourceView vt323 = LoadRcDataResource(hInst, IDR_FONT_VT323);
        if (vt323.data != nullptr && vt323.size > 0)
        {
            ImFontConfig cfg;
            cfg.FontDataOwnedByAtlas = false;
            cfg.OversampleH = 2;
            cfg.OversampleV = 2;
            displayFont = atlas->AddFontFromMemoryTTF(
                vt323.data,
                vt323.size,
                kDisplayBaseSize,
                &cfg);
            if (displayFont != nullptr)
            {
                MergeFallbackSystemFonts(atlas, kDisplayBaseSize);
            }
        }

        if (displayFont == nullptr)
        {
            Logger::warn("Embedded VT323-Regular.ttf unavailable; falling back to body font.");
            displayFont = bodyFont;
        }

        io.FontDefault = bodyFont;
        return bodyFont != nullptr && displayFont != nullptr;
    }

    ImFont* AppFonts::Body() const noexcept
    {
        return bodyFont != nullptr ? bodyFont : ImGui::GetFont();
    }

    ImFont* AppFonts::Display() const noexcept
    {
        return displayFont != nullptr ? displayFont : Body();
    }
}
