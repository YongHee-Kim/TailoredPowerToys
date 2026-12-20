#include "pch.h"

#include "SettingsModel.h"

#include <common/Display/dpi_aware.h>
#include <common/interop/shared_constants.h>
#include <common/logger/logger.h>
#include <common/SettingsAPI/FileWatcher.h>
#include <common/SettingsAPI/settings_helpers.h>
#include <common/Themes/theme_helpers.h>
#include <common/Themes/windows_colors.h>
#include <common/utils/logger_helper.h>
#include <common/utils/process_path.h>
#include <common/version/version.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace
{
    constexpr wchar_t kSingleInstanceMutexName[] = L"Local\\PowerToys_SettingsUI_InstanceMutex";
    constexpr wchar_t kWindowTitle[] = L"PowerToys Settings";
    constexpr UINT WM_APP_SETTINGS_FILE_CHANGED = WM_APP + 101;
    constexpr UINT_PTR kSettingsReloadTimerId = 1;
    constexpr UINT kDebounceReloadMs = 150;
    constexpr int64_t kSelfWriteSuppressionMs = 500;
    constexpr float kBaseWindowWidth = 960.0f;
    constexpr float kBaseWindowHeight = 640.0f;
    constexpr float kMinWindowWidth = 640.0f;
    constexpr float kMinWindowHeight = 420.0f;
    constexpr float kBaseFontSize = 15.0f;
    constexpr int kActiveBurstFrames = 8;

    std::atomic<int64_t> g_lastSelfWriteMs{ 0 };

    int64_t SteadyNowMs() noexcept
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    struct ThemePalette
    {
        ImVec4 windowBg;
        ImVec4 panelBg;
        ImVec4 border;
        ImVec4 textPrimary;
        ImVec4 textSecondary;
        ImVec4 tileOnFill;
        ImVec4 tileOnHover;
        ImVec4 tileOnActive;
        ImVec4 tileOnBorder;
        ImVec4 badgeOnFill;
        ImVec4 badgeOnText;
        ImVec4 tileOffFill;
        ImVec4 tileOffHover;
        ImVec4 tileOffActive;
        ImVec4 tileOffBorder;
        ImVec4 badgeOffFill;
        ImVec4 badgeOffText;
        ImVec4 emptyTileFill;
        ImVec4 emptyTileBorder;
    };

    ThemePalette BuildPalette(bool darkMode) noexcept
    {
        if (darkMode)
        {
            return ThemePalette{
                .windowBg = ImVec4(0.118f, 0.118f, 0.118f, 1.0f),
                .panelBg = ImVec4(0.145f, 0.145f, 0.149f, 1.0f),
                .border = ImVec4(0.240f, 0.240f, 0.255f, 1.0f),
                .textPrimary = ImVec4(0.953f, 0.953f, 0.953f, 1.0f),
                .textSecondary = ImVec4(0.608f, 0.608f, 0.643f, 1.0f),
                .tileOnFill = ImVec4(0.102f, 0.227f, 0.361f, 1.0f),
                .tileOnHover = ImVec4(0.129f, 0.282f, 0.439f, 1.0f),
                .tileOnActive = ImVec4(0.082f, 0.188f, 0.298f, 1.0f),
                .tileOnBorder = ImVec4(0.298f, 0.761f, 1.000f, 1.0f),
                .badgeOnFill = ImVec4(0.000f, 0.471f, 0.831f, 1.0f),
                .badgeOnText = ImVec4(1.000f, 1.000f, 1.000f, 1.0f),
                .tileOffFill = ImVec4(0.176f, 0.176f, 0.188f, 1.0f),
                .tileOffHover = ImVec4(0.216f, 0.216f, 0.231f, 1.0f),
                .tileOffActive = ImVec4(0.149f, 0.149f, 0.161f, 1.0f),
                .tileOffBorder = ImVec4(0.271f, 0.271f, 0.290f, 1.0f),
                .badgeOffFill = ImVec4(0.282f, 0.282f, 0.306f, 1.0f),
                .badgeOffText = ImVec4(0.784f, 0.784f, 0.808f, 1.0f),
                .emptyTileFill = ImVec4(0.125f, 0.125f, 0.133f, 1.0f),
                .emptyTileBorder = ImVec4(0.196f, 0.196f, 0.212f, 1.0f)
            };
        }

        return ThemePalette{
            .windowBg = ImVec4(0.953f, 0.953f, 0.953f, 1.0f),
            .panelBg = ImVec4(1.000f, 1.000f, 1.000f, 1.0f),
            .border = ImVec4(0.840f, 0.840f, 0.865f, 1.0f),
            .textPrimary = ImVec4(0.102f, 0.102f, 0.122f, 1.0f),
            .textSecondary = ImVec4(0.431f, 0.431f, 0.471f, 1.0f),
            .tileOnFill = ImVec4(0.902f, 0.949f, 0.988f, 1.0f),
            .tileOnHover = ImVec4(0.835f, 0.914f, 0.980f, 1.0f),
            .tileOnActive = ImVec4(0.761f, 0.867f, 0.969f, 1.0f),
            .tileOnBorder = ImVec4(0.000f, 0.404f, 0.753f, 1.0f),
            .badgeOnFill = ImVec4(0.000f, 0.404f, 0.753f, 1.0f),
            .badgeOnText = ImVec4(1.000f, 1.000f, 1.000f, 1.0f),
            .tileOffFill = ImVec4(0.961f, 0.961f, 0.969f, 1.0f),
            .tileOffHover = ImVec4(0.922f, 0.922f, 0.937f, 1.0f),
            .tileOffActive = ImVec4(0.875f, 0.875f, 0.898f, 1.0f),
            .tileOffBorder = ImVec4(0.816f, 0.816f, 0.839f, 1.0f),
            .badgeOffFill = ImVec4(0.863f, 0.863f, 0.886f, 1.0f),
            .badgeOffText = ImVec4(0.290f, 0.290f, 0.322f, 1.0f),
            .emptyTileFill = ImVec4(0.980f, 0.980f, 0.988f, 1.0f),
            .emptyTileBorder = ImVec4(0.902f, 0.902f, 0.925f, 1.0f)
        };
    }

    struct AppState
    {
        HWND hwnd = nullptr;
        wil::com_ptr<ID3D11Device> d3dDevice;
        wil::com_ptr<ID3D11DeviceContext> d3dContext;
        wil::com_ptr<IDXGISwapChain> swapChain;
        wil::com_ptr<ID3D11RenderTargetView> renderTargetView;

        std::wstring settingsPath;
        std::wstring exeDirectory;
        std::array<SettingsGui::ModuleSlotInfo, SettingsGui::kGridSlotCount> slots = SettingsGui::BuildDefaultGridSlots();
        std::array<std::string, SettingsGui::kGridSlotCount> displayNamesUtf8{};
        std::string productVersionUtf8;

        UINT dpi = DPIAware::DEFAULT_DPI;
        bool darkMode = true;
        ThemePalette palette = BuildPalette(true);
        bool minimized = false;
        bool occluded = false;
        bool pendingStyleUpdate = true;
        bool requestOpenAbout = false;
        UINT pendingResizeWidth = 0;
        UINT pendingResizeHeight = 0;
        int activeFrames = kActiveBurstFrames;

        void RequestFrames(int count = kActiveBurstFrames) noexcept
        {
            activeFrames = std::max(activeFrames, count);
        }

        float GetDpiScale() const noexcept
        {
            return static_cast<float>(dpi) / static_cast<float>(DPIAware::DEFAULT_DPI);
        }
    };

    void ApplyImGuiThemeAndScale(AppState& state)
    {
        state.palette = BuildPalette(state.darkMode);

        ImGuiStyle style;
        if (state.darkMode)
        {
            ImGui::StyleColorsDark(&style);
        }
        else
        {
            ImGui::StyleColorsLight(&style);
        }

        style.WindowBorderSize = 0.0f;
        style.WindowRounding = 0.0f;
        style.ChildRounding = 6.0f;
        style.ChildBorderSize = 1.0f;
        style.FrameRounding = 5.0f;
        style.PopupRounding = 8.0f;
        style.PopupBorderSize = 1.0f;
        style.WindowPadding = ImVec2(10.0f, 10.0f);
        style.FramePadding = ImVec2(8.0f, 5.0f);
        style.ItemSpacing = ImVec2(10.0f, 10.0f);

        style.Colors[ImGuiCol_WindowBg] = state.palette.windowBg;
        style.Colors[ImGuiCol_ChildBg] = state.palette.panelBg;
        style.Colors[ImGuiCol_PopupBg] = state.palette.panelBg;
        style.Colors[ImGuiCol_Border] = state.palette.border;
        style.Colors[ImGuiCol_MenuBarBg] = state.palette.windowBg;
        style.Colors[ImGuiCol_Text] = state.palette.textPrimary;
        style.Colors[ImGuiCol_TextDisabled] = state.palette.textSecondary;

        const float scale = state.GetDpiScale();
        style.ScaleAllSizes(scale);
        style.FontScaleDpi = scale;

        ImGui::GetStyle() = style;
        state.pendingStyleUpdate = false;
    }

    void ApplyWindowChrome(HWND hwnd, bool darkMode) noexcept
    {
        const DWM_WINDOW_CORNER_PREFERENCE cornerPreference = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPreference, sizeof(cornerPreference));
        ThemeHelpers::SetImmersiveDarkMode(hwnd, darkMode);
    }

    void LoadAppFont()
    {
        ImGuiIO& io = ImGui::GetIO();
        constexpr const char* kSegoeUiPath = "C:\\Windows\\Fonts\\segoeui.ttf";
        const DWORD attrs = GetFileAttributesA(kSegoeUiPath);
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0)
        {
            if (io.Fonts->AddFontFromFileTTF(kSegoeUiPath, kBaseFontSize) != nullptr)
            {
                return;
            }
        }
        io.Fonts->AddFontDefault();
    }

    void CreateRenderTarget(AppState& state)
    {
        state.renderTargetView.reset();
        wil::com_ptr<ID3D11Texture2D> backBuffer;
        if (SUCCEEDED(state.swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), backBuffer.put_void())))
        {
            state.d3dDevice->CreateRenderTargetView(backBuffer.get(), nullptr, state.renderTargetView.put());
        }
    }

    bool CreateDeviceD3D(AppState& state)
    {
        RECT clientRect{};
        GetClientRect(state.hwnd, &clientRect);
        const UINT width = static_cast<UINT>(std::max<LONG>(1, clientRect.right - clientRect.left));
        const UINT height = static_cast<UINT>(std::max<LONG>(1, clientRect.bottom - clientRect.top));

        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferCount = 2;
        sd.BufferDesc.Width = width;
        sd.BufferDesc.Height = height;
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferDesc.RefreshRate.Numerator = 60;
        sd.BufferDesc.RefreshRate.Denominator = 1;
        sd.Flags = 0;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow = state.hwnd;
        sd.SampleDesc.Count = 1;
        sd.SampleDesc.Quality = 0;
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

        constexpr D3D_FEATURE_LEVEL kFeatureLevels[] = {
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_0
        };
        D3D_FEATURE_LEVEL createdLevel = D3D_FEATURE_LEVEL_11_0;

        HRESULT hr = D3D11CreateDeviceAndSwapChain(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            0,
            kFeatureLevels,
            static_cast<UINT>(std::size(kFeatureLevels)),
            D3D11_SDK_VERSION,
            &sd,
            state.swapChain.put(),
            state.d3dDevice.put(),
            &createdLevel,
            state.d3dContext.put());
        if (FAILED(hr))
        {
            hr = D3D11CreateDeviceAndSwapChain(
                nullptr,
                D3D_DRIVER_TYPE_WARP,
                nullptr,
                0,
                kFeatureLevels,
                static_cast<UINT>(std::size(kFeatureLevels)),
                D3D11_SDK_VERSION,
                &sd,
                state.swapChain.put(),
                state.d3dDevice.put(),
                &createdLevel,
                state.d3dContext.put());
        }

        if (FAILED(hr))
        {
            Logger::error(L"Failed to create D3D11 device and swap chain: HRESULT 0x{:08X}", static_cast<unsigned int>(hr));
            return false;
        }

        CreateRenderTarget(state);
        return state.renderTargetView != nullptr;
    }

    void CleanupDeviceD3D(AppState& state) noexcept
    {
        state.renderTargetView.reset();
        state.swapChain.reset();
        state.d3dContext.reset();
        state.d3dDevice.reset();
    }

    void ReloadSettingsFromDisk(AppState& state)
    {
        std::string jsonContent;
        if (!SettingsGui::ReadFileUtf8(state.settingsPath, jsonContent))
        {
            jsonContent.clear();
        }
        SettingsGui::ApplyEnabledStatesFromJson(state.slots, jsonContent);
        SettingsGui::RefreshBuiltStatus(state.slots, state.exeDirectory);
        state.RequestFrames();
    }

    std::string BuildDefaultSettingsJson(const std::array<SettingsGui::ModuleSlotInfo, SettingsGui::kGridSlotCount>& slots)
    {
        std::string json;
        for (const auto& slot : slots)
        {
            if (slot.occupied)
            {
                json = SettingsGui::ToggleModuleInJson(json, slot.settingsKey, true);
            }
        }
        return json;
    }

    void OpenSettingsJsonInEditor(AppState& state)
    {
        std::error_code ec;
        if (!std::filesystem::exists(state.settingsPath, ec))
        {
            const std::string defaultJson = BuildDefaultSettingsJson(state.slots);
            g_lastSelfWriteMs.store(SteadyNowMs());
            if (SettingsGui::WriteFileUtf8Atomic(state.settingsPath, defaultJson))
            {
                g_lastSelfWriteMs.store(SteadyNowMs());
            }
            else
            {
                Logger::error(L"Failed to create default settings.json at {}", state.settingsPath);
            }
        }

        const HINSTANCE result = ShellExecuteW(state.hwnd, L"open", state.settingsPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32)
        {
            Logger::warn(L"ShellExecuteW failed to open {} (code {})", state.settingsPath, reinterpret_cast<INT_PTR>(result));
        }
    }

    void ToggleModuleSlot(AppState& state, int index)
    {
        SettingsGui::ModuleSlotInfo& slot = state.slots[static_cast<size_t>(index)];
        if (!slot.occupied)
        {
            return;
        }

        const bool previousValue = slot.enabled;
        const bool newValue = !previousValue;

        std::error_code ec;
        const bool fileExists = std::filesystem::exists(state.settingsPath, ec);
        std::string existingJson;
        if (fileExists && !SettingsGui::ReadFileUtf8(state.settingsPath, existingJson))
        {
            Logger::error(L"Failed to read existing settings.json before toggling {}", slot.settingsKey);
            return;
        }

        const std::string updatedJson = SettingsGui::ToggleModuleInJson(existingJson, slot.settingsKey, newValue);

        g_lastSelfWriteMs.store(SteadyNowMs());
        if (!SettingsGui::WriteFileUtf8Atomic(state.settingsPath, updatedJson))
        {
            Logger::error(L"Failed to write settings.json while toggling {}", slot.settingsKey);
            return;
        }
        g_lastSelfWriteMs.store(SteadyNowMs());

        slot.enabled = newValue;
        state.RequestFrames();

        if (HWND trayHwnd = FindWindowW(SettingsGui::kRunnerTrayWindowClassName, nullptr); trayHwnd != nullptr)
        {
            PostMessageW(trayHwnd, WM_COMMAND, SettingsGui::kRunnerCmdReloadSettings, 0);
        }
    }

    void ClosePowerToysAndSettings(AppState& state) noexcept
    {
        if (HWND trayHwnd = FindWindowW(SettingsGui::kRunnerTrayWindowClassName, nullptr); trayHwnd != nullptr)
        {
            PostMessageW(trayHwnd, WM_COMMAND, SettingsGui::kRunnerCmdClosePowerToys, 0);
        }
        PostMessageW(state.hwnd, WM_CLOSE, 0, 0);
    }

    void DrawModuleTile(
        ImDrawList* drawList,
        const AppState& state,
        int index,
        const ImVec2& tileMin,
        const ImVec2& tileMax,
        bool hovered,
        bool active)
    {
        const SettingsGui::ModuleSlotInfo& slot = state.slots[static_cast<size_t>(index)];
        const ThemePalette& palette = state.palette;
        const float scale = state.GetDpiScale();
        const float rounding = 6.0f * scale;
        const float borderThickness = (slot.enabled ? 1.5f : 1.0f) * scale;

        ImVec4 fillColor;
        ImVec4 borderColor;
        if (slot.enabled)
        {
            fillColor = active ? palette.tileOnActive : (hovered ? palette.tileOnHover : palette.tileOnFill);
            borderColor = palette.tileOnBorder;
        }
        else
        {
            fillColor = active ? palette.tileOffActive : (hovered ? palette.tileOffHover : palette.tileOffFill);
            borderColor = palette.tileOffBorder;
        }

        drawList->AddRectFilled(tileMin, tileMax, ImGui::ColorConvertFloat4ToU32(fillColor), rounding);
        drawList->AddRect(tileMin, tileMax, ImGui::ColorConvertFloat4ToU32(borderColor), rounding, 0, borderThickness);

        const float padX = 8.0f * scale;
        const float padY = 6.0f * scale;
        const float tileW = std::max(1.0f, tileMax.x - tileMin.x);
        const float tileH = std::max(1.0f, tileMax.y - tileMin.y);
        const float innerW = std::max(1.0f, tileW - padX * 2.0f);
        const float centerX = tileMin.x + tileW * 0.5f;

        drawList->PushClipRect(ImVec2(tileMin.x + 2.0f, tileMin.y + 2.0f), ImVec2(tileMax.x - 2.0f, tileMax.y - 2.0f), true);

        ImFont* font = ImGui::GetFont();
        const float nameFontSize = ImGui::GetFontSize();
        const float badgeFontSize = std::max(10.0f, nameFontSize * 0.80f);
        const float captionFontSize = std::max(10.0f, nameFontSize * 0.76f);

        const std::string& label = state.displayNamesUtf8[static_cast<size_t>(index)];
        const ImVec2 nameSize = font->CalcTextSizeA(nameFontSize, innerW, innerW, label.c_str());

        const char* badgeText = slot.enabled ? "ON" : "OFF";
        const ImVec2 badgeTextSize = font->CalcTextSizeA(badgeFontSize, FLT_MAX, 0.0f, badgeText);
        const float badgePadX = 10.0f * scale;
        const float badgePadY = 2.0f * scale;
        const float badgeW = badgeTextSize.x + badgePadX * 2.0f;
        const float badgeH = badgeTextSize.y + badgePadY * 2.0f;

        const char* captionText = "Not built";
        const ImVec2 captionSize = slot.built ? ImVec2(0.0f, 0.0f) : font->CalcTextSizeA(captionFontSize, innerW, innerW, captionText);
        const float sectionGap = 6.0f * scale;
        const float captionGap = slot.built ? 0.0f : 3.0f * scale;
        const float totalHeight = nameSize.y + sectionGap + badgeH + captionGap + captionSize.y;

        float cursorY = tileMin.y + std::max(padY, (tileH - totalHeight) * 0.5f);

        // Draw centered wrapped display name.
        const float nameX = tileMin.x + std::max(padX, (tileW - std::min(nameSize.x, innerW)) * 0.5f);
        drawList->AddText(
            font,
            nameFontSize,
            ImVec2(std::floor(nameX), std::floor(cursorY)),
            ImGui::ColorConvertFloat4ToU32(palette.textPrimary),
            label.c_str(),
            nullptr,
            innerW);
        cursorY += nameSize.y + sectionGap;

        // Draw status pill badge.
        const ImVec2 badgeMin(std::floor(centerX - badgeW * 0.5f), std::floor(cursorY));
        const ImVec2 badgeMax(badgeMin.x + badgeW, badgeMin.y + badgeH);
        const ImVec4 badgeBg = slot.enabled ? palette.badgeOnFill : palette.badgeOffFill;
        const ImVec4 badgeFg = slot.enabled ? palette.badgeOnText : palette.badgeOffText;
        drawList->AddRectFilled(badgeMin, badgeMax, ImGui::ColorConvertFloat4ToU32(badgeBg), badgeH * 0.5f);
        drawList->AddText(
            font,
            badgeFontSize,
            ImVec2(std::floor(centerX - badgeTextSize.x * 0.5f), std::floor(badgeMin.y + badgePadY)),
            ImGui::ColorConvertFloat4ToU32(badgeFg),
            badgeText);
        cursorY += badgeH + captionGap;

        // Draw subtle "Not built" caption if DLL is absent.
        if (!slot.built)
        {
            const float captionX = centerX - captionSize.x * 0.5f;
            drawList->AddText(
                font,
                captionFontSize,
                ImVec2(std::floor(captionX), std::floor(cursorY)),
                ImGui::ColorConvertFloat4ToU32(palette.textSecondary),
                captionText);
        }

        drawList->PopClipRect();
    }

    void RenderUi(AppState& state)
    {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->Pos);
        ImGui::SetNextWindowSize(viewport->Size);

        constexpr ImGuiWindowFlags kRootFlags =
            ImGuiWindowFlags_NoDecoration |
            ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoBringToFrontOnFocus |
            ImGuiWindowFlags_MenuBar;

        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        if (ImGui::Begin("##PowerToysSettingsRoot", nullptr, kRootFlags))
        {
            if (ImGui::BeginMenuBar())
            {
                if (ImGui::BeginMenu("Main"))
                {
                    if (ImGui::MenuItem("Open settings.json"))
                    {
                        OpenSettingsJsonInEditor(state);
                        state.RequestFrames();
                    }
                    if (ImGui::MenuItem("Close PowerToys"))
                    {
                        ClosePowerToysAndSettings(state);
                    }
                    ImGui::EndMenu();
                }

                if (ImGui::BeginMenu("About"))
                {
                    if (ImGui::MenuItem("About"))
                    {
                        state.requestOpenAbout = true;
                        state.RequestFrames();
                    }
                    ImGui::EndMenu();
                }

                ImGui::EndMenuBar();
            }

            const float scale = state.GetDpiScale();
            const float contentW = ImGui::GetContentRegionAvail().x;
            const float leftWidth = std::clamp(std::floor(contentW * 0.24f), 180.0f * scale, 280.0f * scale);

            // Left Panel: intentionally empty.
            ImGui::BeginChild("LeftPanel", ImVec2(leftWidth, 0.0f), ImGuiChildFlags_Borders);
            ImGui::EndChild();

            ImGui::SameLine();

            // Right Panel: 5x5 grid of 25 identical-size cells.
            ImGui::BeginChild(
                "RightGridPanel",
                ImVec2(0.0f, 0.0f),
                ImGuiChildFlags_Borders,
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

            const float spacing = std::floor(10.0f * scale);
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(spacing, spacing));

            const ImVec2 avail = ImGui::GetContentRegionAvail();
            const float cellW = std::max(1.0f, std::floor((avail.x - spacing * static_cast<float>(SettingsGui::kGridCols - 1)) / static_cast<float>(SettingsGui::kGridCols)));
            const float cellH = std::max(1.0f, std::floor((avail.y - spacing * static_cast<float>(SettingsGui::kGridRows - 1)) / static_cast<float>(SettingsGui::kGridRows)));
            const ImVec2 cellSize(cellW, cellH);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            const ImU32 emptyFillU32 = ImGui::ColorConvertFloat4ToU32(state.palette.emptyTileFill);
            const ImU32 emptyBorderU32 = ImGui::ColorConvertFloat4ToU32(state.palette.emptyTileBorder);
            const float rounding = 6.0f * scale;
            const float emptyBorderThickness = 1.0f * scale;

            for (int i = 0; i < SettingsGui::kGridSlotCount; ++i)
            {
                const int col = i % SettingsGui::kGridCols;
                if (col > 0)
                {
                    ImGui::SameLine();
                }

                const SettingsGui::ModuleSlotInfo& slot = state.slots[static_cast<size_t>(i)];
                if (slot.occupied)
                {
                    ImGui::PushID(i);
                    const ImVec2 tileMin = ImGui::GetCursorScreenPos();
                    const ImVec2 tileMax(tileMin.x + cellSize.x, tileMin.y + cellSize.y);
                    const bool clicked = ImGui::InvisibleButton("##tile", cellSize);
                    const bool hovered = ImGui::IsItemHovered();
                    const bool active = ImGui::IsItemActive();

                    DrawModuleTile(drawList, state, i, tileMin, tileMax, hovered, active);
                    if (clicked)
                    {
                        ToggleModuleSlot(state, i);
                    }
                    ImGui::PopID();
                }
                else
                {
                    const ImVec2 tileMin = ImGui::GetCursorScreenPos();
                    const ImVec2 tileMax(tileMin.x + cellSize.x, tileMin.y + cellSize.y);
                    ImGui::Dummy(cellSize);
                    drawList->AddRectFilled(tileMin, tileMax, emptyFillU32, rounding);
                    drawList->AddRect(tileMin, tileMax, emptyBorderU32, rounding, 0, emptyBorderThickness);
                }
            }

            ImGui::PopStyleVar();
            ImGui::EndChild();

            if (state.requestOpenAbout)
            {
                ImGui::OpenPopup("About Tailored PowerToys");
                state.requestOpenAbout = false;
            }

            const ImVec2 center = viewport->GetCenter();
            ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
            if (ImGui::BeginPopupModal("About Tailored PowerToys", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
            {
                const int builtCount = SettingsGui::CountBuiltModules(state.slots);
                ImGui::Text("PowerToys %s", state.productVersionUtf8.c_str());
                ImGui::Separator();
                ImGui::Spacing();
                ImGui::TextUnformatted("Target: Windows 11 (x64 / ARM64) - Pure Native C++");
                ImGui::Text("Modules: %d / %d built", builtCount, SettingsGui::kModuleCount);
                ImGui::Text("Dear ImGui %s (https://github.com/ocornut/imgui)", ImGui::GetVersion());
                ImGui::Spacing();

                const float buttonWidth = 100.0f * scale;
                const float availModalW = ImGui::GetContentRegionAvail().x;
                if (availModalW > buttonWidth)
                {
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (availModalW - buttonWidth) * 0.5f);
                }
                if (ImGui::Button("Close", ImVec2(buttonWidth, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
                {
                    ImGui::CloseCurrentPopup();
                    state.RequestFrames();
                }
                ImGui::EndPopup();
            }
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
    }

    wil::unique_handle OpenRunnerProcessFromCommandLine()
    {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv == nullptr)
        {
            return {};
        }

        wil::unique_handle processHandle;
        for (int i = 1; i + 1 < argc; ++i)
        {
            if (argv[i] != nullptr && _wcsicmp(argv[i], L"--pid") == 0 && argv[i + 1] != nullptr)
            {
                wchar_t* endPtr = nullptr;
                const unsigned long pid = wcstoul(argv[i + 1], &endPtr, 10);
                if (pid > 0 && endPtr != argv[i + 1] && *endPtr == L'\0')
                {
                    processHandle.reset(OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid)));
                    if (!processHandle)
                    {
                        Logger::warn(L"Failed to open Runner process PID {}: {}", pid, GetLastError());
                    }
                }
                break;
            }
        }

        LocalFree(argv);
        return processHandle;
    }

    LRESULT CALLBACK SettingsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == WM_NCCREATE)
        {
            const auto* createStruct = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            if (createStruct != nullptr)
            {
                auto* state = static_cast<AppState*>(createStruct->lpCreateParams);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
                if (state != nullptr)
                {
                    state->hwnd = hwnd;
                }
            }
        }

        auto* state = reinterpret_cast<AppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

        if (ImGui::GetCurrentContext() != nullptr)
        {
            if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam) != 0)
            {
                if (state != nullptr)
                {
                    state->RequestFrames();
                }
                return 1;
            }
        }

        if (state != nullptr)
        {
            switch (msg)
            {
            case WM_MOUSEMOVE:
            case WM_LBUTTONDOWN:
            case WM_LBUTTONUP:
            case WM_LBUTTONDBLCLK:
            case WM_RBUTTONDOWN:
            case WM_RBUTTONUP:
            case WM_MOUSEWHEEL:
            case WM_MOUSEHWHEEL:
            case WM_KEYDOWN:
            case WM_KEYUP:
            case WM_SYSKEYDOWN:
            case WM_SYSKEYUP:
            case WM_CHAR:
            case WM_SETFOCUS:
            case WM_KILLFOCUS:
            case WM_ACTIVATE:
                state->RequestFrames();
                break;
            case WM_PAINT:
                ValidateRect(hwnd, nullptr);
                state->RequestFrames(4);
                return 0;
            case WM_SIZE:
                if (wParam == SIZE_MINIMIZED)
                {
                    state->minimized = true;
                }
                else
                {
                    state->minimized = false;
                    state->pendingResizeWidth = static_cast<UINT>(LOWORD(lParam));
                    state->pendingResizeHeight = static_cast<UINT>(HIWORD(lParam));
                    state->RequestFrames();
                }
                return 0;
            case WM_GETMINMAXINFO:
            {
                auto* minMax = reinterpret_cast<MINMAXINFO*>(lParam);
                const float scale = state->GetDpiScale();
                minMax->ptMinTrackSize.x = static_cast<LONG>(std::ceil(kMinWindowWidth * scale));
                minMax->ptMinTrackSize.y = static_cast<LONG>(std::ceil(kMinWindowHeight * scale));
                return 0;
            }
            case WM_DPICHANGED:
            {
                const UINT newDpi = HIWORD(wParam);
                if (newDpi > 0)
                {
                    state->dpi = newDpi;
                    state->pendingStyleUpdate = true;
                }
                const auto* suggestedRect = reinterpret_cast<const RECT*>(lParam);
                if (suggestedRect != nullptr)
                {
                    SetWindowPos(
                        hwnd,
                        nullptr,
                        suggestedRect->left,
                        suggestedRect->top,
                        suggestedRect->right - suggestedRect->left,
                        suggestedRect->bottom - suggestedRect->top,
                        SWP_NOZORDER | SWP_NOACTIVATE);
                }
                state->RequestFrames();
                return 0;
            }
            case WM_SETTINGCHANGE:
            {
                const bool newDarkMode = WindowsColors::is_dark_mode();
                if (newDarkMode != state->darkMode)
                {
                    state->darkMode = newDarkMode;
                    state->pendingStyleUpdate = true;
                    ApplyWindowChrome(hwnd, newDarkMode);
                    state->RequestFrames();
                }
                break;
            }
            case WM_APP_SETTINGS_FILE_CHANGED:
                SetTimer(hwnd, kSettingsReloadTimerId, kDebounceReloadMs, nullptr);
                state->RequestFrames(2);
                return 0;
            case WM_TIMER:
                if (wParam == kSettingsReloadTimerId)
                {
                    KillTimer(hwnd, kSettingsReloadTimerId);
                    ReloadSettingsFromDisk(*state);
                    return 0;
                }
                break;
            case WM_CLOSE:
                DestroyWindow(hwnd);
                return 0;
            case WM_DESTROY:
                KillTimer(hwnd, kSettingsReloadTimerId);
                PostQuitMessage(0);
                return 0;
            case WM_NCDESTROY:
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                break;
            default:
                break;
            }
        }

        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    RECT ComputeInitialWindowRect(UINT dpi) noexcept
    {
        POINT cursorPos{};
        GetCursorPos(&cursorPos);
        HMONITOR monitor = MonitorFromPoint(cursorPos, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO monitorInfo{};
        monitorInfo.cbSize = sizeof(monitorInfo);
        GetMonitorInfoW(monitor, &monitorInfo);

        const float scale = static_cast<float>(dpi) / static_cast<float>(DPIAware::DEFAULT_DPI);
        const int width = static_cast<int>(std::round(kBaseWindowWidth * scale));
        const int height = static_cast<int>(std::round(kBaseWindowHeight * scale));

        const int workW = monitorInfo.rcWork.right - monitorInfo.rcWork.left;
        const int workH = monitorInfo.rcWork.bottom - monitorInfo.rcWork.top;
        const int left = monitorInfo.rcWork.left + std::max(0, (workW - width) / 2);
        const int top = monitorInfo.rcWork.top + std::max(0, (workH - height) / 2);

        return RECT{ left, top, left + width, top + height };
    }
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, PWSTR /*pCmdLine*/, int nCmdShow)
{
    DPIAware::EnableDPIAwarenessForThisProcess();
    winrt::init_apartment(winrt::apartment_type::single_threaded);

    LoggerHelpers::init_logger(L"SettingsUI", L"SettingsUI", "SettingsUI");

    // Single-instance guard: focus existing Settings window if already running.
    wil::unique_mutex_nothrow singleInstanceMutex(CreateMutexW(nullptr, TRUE, kSingleInstanceMutexName));
    if (!singleInstanceMutex || GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (HWND existing = FindWindowW(SettingsGui::kSettingsWindowClassName, nullptr); existing != nullptr)
        {
            if (IsIconic(existing))
            {
                ShowWindow(existing, SW_RESTORE);
            }
            SetForegroundWindow(existing);
        }
        return 0;
    }

    AppState state{};
    state.settingsPath = PTSettingsHelper::get_powertoys_general_save_file_location();
    state.exeDirectory = get_module_folderpath();
    state.productVersionUtf8 = SettingsGui::WideToUtf8(get_product_version());
    state.darkMode = WindowsColors::is_dark_mode();
    DPIAware::GetScreenDPIForCursor(state.dpi);

    for (size_t i = 0; i < state.slots.size(); ++i)
    {
        if (state.slots[i].occupied)
        {
            state.displayNamesUtf8[i] = SettingsGui::WideToUtf8(state.slots[i].displayName);
        }
    }

    ReloadSettingsFromDisk(state);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = SettingsWndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = SettingsGui::kSettingsWindowClassName;
    if (RegisterClassExW(&wc) == 0)
    {
        Logger::error(L"Failed to register window class: {}", GetLastError());
        return 1;
    }

    const RECT initialRect = ComputeInitialWindowRect(state.dpi);
    HWND hwnd = CreateWindowExW(
        0,
        SettingsGui::kSettingsWindowClassName,
        kWindowTitle,
        WS_OVERLAPPEDWINDOW,
        initialRect.left,
        initialRect.top,
        initialRect.right - initialRect.left,
        initialRect.bottom - initialRect.top,
        nullptr,
        nullptr,
        hInstance,
        &state);
    if (hwnd == nullptr)
    {
        Logger::error(L"Failed to create Settings window: {}", GetLastError());
        UnregisterClassW(SettingsGui::kSettingsWindowClassName, hInstance);
        return 1;
    }

    DPIAware::GetScreenDPIForWindow(hwnd, state.dpi);
    ApplyWindowChrome(hwnd, state.darkMode);

    if (!CreateDeviceD3D(state))
    {
        CleanupDeviceD3D(state);
        DestroyWindow(hwnd);
        UnregisterClassW(SettingsGui::kSettingsWindowClassName, hInstance);
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    LoadAppFont();
    ApplyImGuiThemeAndScale(state);

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(state.d3dDevice.get(), state.d3dContext.get());

    const int initialShowCmd = (nCmdShow == SW_HIDE) ? SW_SHOWNORMAL : nCmdShow;
    ShowWindow(hwnd, initialShowCmd);
    UpdateWindow(hwnd);

    // Watch settings.json with 500 ms self-write suppression and 150 ms debounced UI reload.
    std::unique_ptr<FileWatcher> settingsWatcher = std::make_unique<FileWatcher>(
        state.settingsPath,
        [hwnd]() {
            const int64_t elapsed = SteadyNowMs() - g_lastSelfWriteMs.load();
            if (elapsed >= 0 && elapsed < kSelfWriteSuppressionMs)
            {
                return;
            }
            PostMessageW(hwnd, WM_APP_SETTINGS_FILE_CHANGED, 0, 0);
        });

    // Monitor Runner termination event and optional --pid Runner process handle.
    wil::unique_event_nothrow stopEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    wil::unique_event_nothrow terminateEvent(CreateEventW(nullptr, FALSE, FALSE, CommonSharedConstants::TERMINATE_SETTINGS_SHARED_EVENT));
    wil::unique_handle runnerProcess = OpenRunnerProcessFromCommandLine();

    std::vector<HANDLE> waitHandles;
    if (stopEvent)
    {
        waitHandles.push_back(stopEvent.get());
    }
    if (terminateEvent)
    {
        waitHandles.push_back(terminateEvent.get());
    }
    if (runnerProcess)
    {
        waitHandles.push_back(runnerProcess.get());
    }

    std::thread lifecycleThread([&waitHandles, &stopEvent, &terminateEvent, &runnerProcess, hwnd]() {
        while (!waitHandles.empty())
        {
            const DWORD result = WaitForMultipleObjects(
                static_cast<DWORD>(waitHandles.size()),
                waitHandles.data(),
                FALSE,
                INFINITE);
            if (result < WAIT_OBJECT_0 || result >= WAIT_OBJECT_0 + waitHandles.size())
            {
                break;
            }

            const HANDLE signaled = waitHandles[static_cast<size_t>(result - WAIT_OBJECT_0)];
            if (stopEvent && signaled == stopEvent.get())
            {
                break;
            }
            if (terminateEvent && signaled == terminateEvent.get())
            {
                Logger::info(L"Received TERMINATE_SETTINGS_SHARED_EVENT; closing Settings UI.");
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
                break;
            }
            if (runnerProcess && signaled == runnerProcess.get())
            {
                Logger::info(L"Parent Runner process exited; closing Settings UI.");
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
                break;
            }
        }
    });

    bool done = false;
    while (!done)
    {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT)
            {
                done = true;
            }
        }
        if (done)
        {
            break;
        }

        if (state.minimized || state.occluded || state.activeFrames <= 0)
        {
            const DWORD waitMs = state.minimized ? INFINITE : (state.occluded ? 100U : 250U);
            const DWORD waitResult = MsgWaitForMultipleObjects(0, nullptr, FALSE, waitMs, QS_ALLINPUT);
            if (waitResult == WAIT_OBJECT_0)
            {
                state.RequestFrames(2);
                continue;
            }
            if (state.occluded)
            {
                const HRESULT testHr = state.swapChain->Present(0, DXGI_PRESENT_TEST);
                state.occluded = (testHr == DXGI_STATUS_OCCLUDED);
                if (!state.occluded)
                {
                    state.RequestFrames(4);
                }
            }
            if (state.minimized || state.occluded || state.activeFrames <= 0)
            {
                continue;
            }
        }

        if (state.pendingStyleUpdate)
        {
            ApplyImGuiThemeAndScale(state);
        }

        if (state.pendingResizeWidth != 0 && state.pendingResizeHeight != 0)
        {
            state.renderTargetView.reset();
            state.swapChain->ResizeBuffers(0, state.pendingResizeWidth, state.pendingResizeHeight, DXGI_FORMAT_UNKNOWN, 0);
            state.pendingResizeWidth = 0;
            state.pendingResizeHeight = 0;
            CreateRenderTarget(state);
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        RenderUi(state);

        ImGui::Render();

        const ImVec4& bg = state.palette.windowBg;
        const float clearColor[4] = { bg.x * bg.w, bg.y * bg.w, bg.z * bg.w, bg.w };
        ID3D11RenderTargetView* rtv = state.renderTargetView.get();
        if (rtv != nullptr)
        {
            state.d3dContext->OMSetRenderTargets(1, &rtv, nullptr);
            state.d3dContext->ClearRenderTargetView(rtv, clearColor);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        }

        const HRESULT presentHr = state.swapChain->Present(1, 0);
        state.occluded = (presentHr == DXGI_STATUS_OCCLUDED);

        if (state.activeFrames > 0)
        {
            --state.activeFrames;
        }
    }

    // Clean shutdown order.
    settingsWatcher.reset();
    if (stopEvent)
    {
        SetEvent(stopEvent.get());
    }
    if (lifecycleThread.joinable())
    {
        lifecycleThread.join();
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    CleanupDeviceD3D(state);

    if (IsWindow(hwnd))
    {
        DestroyWindow(hwnd);
    }
    UnregisterClassW(SettingsGui::kSettingsWindowClassName, hInstance);

    return 0;
}
