#pragma once

#include "ModuleCatalog.h"

#include <d3d11.h>
#include <imgui.h>
#include <wil/com.h>

namespace SettingsGui
{
    namespace UiIcon
    {
        inline constexpr int Gear = 13;
        inline constexpr int Keycap = 14;
        inline constexpr int Warning = 15;
        inline constexpr int Lock = 16;
        inline constexpr int DragGrip = 17;
        inline constexpr int Back = 18;
        inline constexpr int Check = 19;
        inline constexpr int Cross = 20;
        inline constexpr int Hazard = 21;
        inline constexpr int Folder = 22;
        inline constexpr int Reset = 23;
        inline constexpr int Sound = 24;
    }

    class IconAtlas
    {
    public:
        static constexpr int kCols = 8;
        static constexpr int kRows = 4;
        static constexpr int kMaxAtlasIndex = kCols * kRows - 1;

        bool Initialize(HINSTANCE hInst, ID3D11Device* device);
        void Shutdown() noexcept;

        bool IsReady() const noexcept { return m_srv != nullptr; }

        void DrawIcon(ImDrawList* dl, int atlasIndex, const ImVec2& pMin, const ImVec2& pMax, ImU32 tint) const;
        void DrawModuleIcon(
            ImDrawList* dl,
            int atlasIndex,
            const IconAccentInfo& accent,
            const ImVec2& pMin,
            const ImVec2& pMax,
            bool isOn,
            bool isInstalled) const;
        void DrawModuleIcon(
            ImDrawList* dl,
            const ModuleDescriptor& desc,
            const ImVec2& pMin,
            const ImVec2& pMax,
            bool isOn,
            bool isInstalled) const;

    private:
        wil::com_ptr<ID3D11ShaderResourceView> m_srv;
        UINT m_width = 0;
        UINT m_height = 0;
    };
}
