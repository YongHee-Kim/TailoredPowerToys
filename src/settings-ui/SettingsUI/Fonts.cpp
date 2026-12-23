#include "pch.h"

#include "Fonts.h"
#include "resource.h"

#include <common/logger/logger.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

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

        // The Korean font is a file next to the executables, so that the windows share one copy of its 5 MB.
        // The bytes stay in memory because the atlas reads glyphs from them on demand.
        std::vector<char>& KoreanFontData(HINSTANCE hInst)
        {
            static std::vector<char> data = [hInst] {
                std::wstring exePath(32768, L'\0');
                exePath.resize(GetModuleFileNameW(hInst, exePath.data(), static_cast<DWORD>(exePath.size())));
                const std::filesystem::path path = std::filesystem::path(exePath).parent_path() /
                                                   L"Assets" / L"SettingsUI" / L"Fonts" / L"DNFForgedBlade-Light.ttf";
                std::ifstream file(path, std::ios::binary);
                std::vector<char> bytes{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
                if (bytes.empty())
                {
                    Logger::warn("DNFForgedBlade-Light.ttf unavailable; Korean text falls back to Malgun Gothic.");
                }
                return bytes;
            }();
            return data;
        }

        void MergeSystemFont(ImFontAtlas* atlas, const char* path, float baseSize)
        {
            if (!FileExistsAnsi(path))
            {
                return;
            }

            ImFontConfig mergeCfg;
            mergeCfg.MergeMode = true;
            mergeCfg.PixelSnapH = true;
            if (atlas->AddFontFromFileTTF(path, baseSize, &mergeCfg) == nullptr)
            {
                Logger::warn("Failed to merge fallback font {}", path);
            }
        }

        // Malgun Gothic comes last and covers what the Korean font doesn't have, such as Hanja.
        void MergeKoreanFonts(ImFontAtlas* atlas, HINSTANCE hInst, float baseSize)
        {
            std::vector<char>& korean = KoreanFontData(hInst);
            if (!korean.empty())
            {
                ImFontConfig mergeCfg;
                mergeCfg.MergeMode = true;
                mergeCfg.FontDataOwnedByAtlas = false;
                mergeCfg.PixelSnapH = true;
                if (atlas->AddFontFromMemoryTTF(korean.data(), static_cast<int>(korean.size()), baseSize, &mergeCfg) == nullptr)
                {
                    Logger::warn("Failed to merge DNFForgedBlade-Light.ttf");
                }
            }
            MergeSystemFont(atlas, "C:\\Windows\\Fonts\\malgun.ttf", baseSize);
        }

        // The first font that has a character draws it. Segoe UI has no Korean, so it can come before the Korean font
        // and keep symbols as they are.
        void MergeFallbackFonts(ImFontAtlas* atlas, HINSTANCE hInst, float baseSize)
        {
            MergeSystemFont(atlas, "C:\\Windows\\Fonts\\segoeui.ttf", baseSize);
            MergeKoreanFonts(atlas, hInst, baseSize);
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
                MergeFallbackFonts(atlas, hInst, kBodyBaseSize);
            }
        }

        if (bodyFont == nullptr)
        {
            Logger::warn("Embedded ShareTechMono-Regular.ttf unavailable; falling back to Segoe UI / default.");
            constexpr const char* kSegoePath = "C:\\Windows\\Fonts\\segoeui.ttf";
            if (FileExistsAnsi(kSegoePath))
            {
                bodyFont = atlas->AddFontFromFileTTF(kSegoePath, kBodyBaseSize);
                if (bodyFont != nullptr)
                {
                    MergeKoreanFonts(atlas, hInst, kBodyBaseSize);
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
                MergeFallbackFonts(atlas, hInst, kDisplayBaseSize);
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
