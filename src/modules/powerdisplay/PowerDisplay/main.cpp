// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "pch.h"

#include "HardwareWorker.h"
#include "IdentifyOverlay.h"
#include "resource.h"

#include <DisplayModels.h>
#include <LinkedBrightness.h>
#include <PowerDisplaySettings.h>
#include <VcpCodes.h>

#include <common/Display/dpi_aware.h>
#include <common/interop/shared_constants.h>
#include <common/logger/logger.h>
#include <common/SettingsAPI/FileWatcher.h>
#include <common/Themes/theme_helpers.h>
#include <common/Themes/windows_colors.h>
#include <common/utils/logger_helper.h>
#include <common/utils/process_path.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace
{
    constexpr wchar_t kSingleInstanceMutexName[] = L"Local\\PowerToys_PowerDisplay_InstanceMutex";
    constexpr wchar_t kWindowClassName[] = L"PowerToys_PowerDisplay_Flyout";
    constexpr wchar_t kWindowTitle[] = L"Power Display";

    constexpr UINT WM_APP_TRAY_ICON = WM_APP + 202;
    constexpr UINT WM_APP_TOGGLE_FLYOUT = WM_APP + 203;
    constexpr UINT WM_APP_REQUEST_RESCAN = WM_APP + 204;
    constexpr UINT WM_APP_APPLY_PROFILE_PIPE = WM_APP + 205;
    constexpr UINT WM_APP_SETTINGS_CHANGED = WM_APP + 206;
    constexpr UINT WM_APP_PROFILES_CHANGED = WM_APP + 207;

    constexpr UINT_PTR kDisplayChangeTimerId = 1;
    constexpr UINT_PTR kSettingsReloadTimerId = 2;
    constexpr UINT_PTR kProfilesReloadTimerId = 3;

    constexpr UINT kTrayIconId = 1;
    constexpr UINT kFileDebounceMs = 150;
    constexpr int64_t kSelfWriteSuppressionMs = 500;
    constexpr ULONGLONG kTrayToggleSuppressMs = 220;
    constexpr ULONGLONG kPipeConnectTimeoutMs = 5000;
    constexpr size_t kMaxPipeAccumulatorBytes = 65536;

    constexpr UINT kMenuShowFlyout = 1001;
    constexpr UINT kMenuRefreshMonitors = 1002;
    constexpr UINT kMenuIdentifyMonitors = 1003;
    constexpr UINT kMenuEditSettings = 1004;
    constexpr UINT kMenuExit = 1005;
    constexpr UINT kMenuProfileBase = 2000;
    constexpr UINT kMenuMaxProfiles = 500;

    constexpr float kFlyoutLogicalWidth = 396.0f;
    constexpr float kFlyoutMinLogicalHeight = 156.0f;
    constexpr float kFlyoutEdgeMargin = 12.0f;
    constexpr float kBaseFontSize = 15.0f;
    constexpr int kActiveBurstFrames = 8;

    std::atomic<int64_t> g_lastSettingsSelfWriteMs{ 0 };
    std::atomic<int64_t> g_lastProfilesSelfWriteMs{ 0 };
    UINT g_taskbarCreatedMessage = 0;

    int64_t SteadyNowMs() noexcept
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    std::string WideToUtf8(std::wstring_view wide)
    {
        if (wide.empty())
        {
            return {};
        }
        const int needed = WideCharToMultiByte(
            CP_UTF8,
            0,
            wide.data(),
            static_cast<int>(wide.size()),
            nullptr,
            0,
            nullptr,
            nullptr);
        if (needed <= 0)
        {
            return {};
        }
        std::string utf8(static_cast<size_t>(needed), '\0');
        WideCharToMultiByte(
            CP_UTF8,
            0,
            wide.data(),
            static_cast<int>(wide.size()),
            utf8.data(),
            needed,
            nullptr,
            nullptr);
        return utf8;
    }

    std::wstring Utf8ToWide(std::string_view utf8)
    {
        if (utf8.empty())
        {
            return {};
        }
        const int needed = MultiByteToWideChar(
            CP_UTF8,
            0,
            utf8.data(),
            static_cast<int>(utf8.size()),
            nullptr,
            0);
        if (needed <= 0)
        {
            return {};
        }
        std::wstring wide(static_cast<size_t>(needed), L'\0');
        MultiByteToWideChar(
            CP_UTF8,
            0,
            utf8.data(),
            static_cast<int>(utf8.size()),
            wide.data(),
            needed);
        return wide;
    }

    std::wstring TrimWide(std::wstring_view text)
    {
        size_t start = 0;
        while (start < text.size() && std::iswspace(text[start]))
        {
            ++start;
        }
        size_t end = text.size();
        while (end > start && std::iswspace(text[end - 1]))
        {
            --end;
        }
        return std::wstring(text.substr(start, end - start));
    }

    std::string CurrentUtcIsoTimestamp()
    {
        SYSTEMTIME st{};
        GetSystemTime(&st);
        return std::format(
            "{:04d}-{:02d}-{:02d}T{:02d}:{:02d}:{:02d}Z",
            st.wYear,
            st.wMonth,
            st.wDay,
            st.wHour,
            st.wMinute,
            st.wSecond);
    }

    bool IdsEqualInsensitive(std::wstring_view lhs, std::wstring_view rhs) noexcept
    {
        if (lhs.size() != rhs.size())
        {
            return false;
        }
        return _wcsnicmp(lhs.data(), rhs.data(), lhs.size()) == 0;
    }

    bool IsMonitorExcluded(const std::vector<std::wstring>& excludedIds, std::wstring_view id) noexcept
    {
        for (const auto& excluded : excludedIds)
        {
            if (IdsEqualInsensitive(excluded, id))
            {
                return true;
            }
        }
        return false;
    }

    bool IsControllable(const PowerDisplayCore::MonitorState& mon) noexcept
    {
        return mon.backend != PowerDisplayCore::MonitorBackend::Unknown && mon.brightness.supported;
    }

    PowerDisplayCore::VcpFeatureState* FindFeatureMutable(PowerDisplayCore::MonitorState& state, uint8_t code) noexcept
    {
        switch (code)
        {
        case PowerDisplayCore::kVcpBrightness:
            return &state.brightness;
        case PowerDisplayCore::kVcpContrast:
            return &state.contrast;
        case PowerDisplayCore::kVcpVolume:
            return &state.volume;
        case PowerDisplayCore::kVcpColorPreset:
            return &state.colorPreset;
        case PowerDisplayCore::kVcpInputSource:
            return &state.inputSource;
        case PowerDisplayCore::kVcpPowerMode:
            return &state.powerMode;
        default:
            return nullptr;
        }
    }

    const PowerDisplayCore::VcpFeatureState* FindFeatureConst(const PowerDisplayCore::MonitorState& state, uint8_t code) noexcept
    {
        switch (code)
        {
        case PowerDisplayCore::kVcpBrightness:
            return &state.brightness;
        case PowerDisplayCore::kVcpContrast:
            return &state.contrast;
        case PowerDisplayCore::kVcpVolume:
            return &state.volume;
        case PowerDisplayCore::kVcpColorPreset:
            return &state.colorPreset;
        case PowerDisplayCore::kVcpInputSource:
            return &state.inputSource;
        case PowerDisplayCore::kVcpPowerMode:
            return &state.powerMode;
        default:
            return nullptr;
        }
    }

    std::vector<uint32_t> BuildDiscreteChoices(const PowerDisplayCore::VcpFeatureState& feat)
    {
        std::vector<uint32_t> values = feat.discreteValues;
        if (values.empty())
        {
            switch (feat.code)
            {
            case PowerDisplayCore::kVcpColorPreset:
                values = { 0x01, 0x02, 0x04, 0x05, 0x06, 0x08, 0x0B, 0x0C, 0x0D };
                break;
            case PowerDisplayCore::kVcpInputSource:
                values = { 0x01, 0x03, 0x0F, 0x10, 0x11, 0x12, 0x13, 0x1B };
                break;
            case PowerDisplayCore::kVcpPowerMode:
                values = { 0x01, 0x04, 0x05 };
                break;
            default:
                break;
            }
        }

        if (std::find(values.begin(), values.end(), feat.currentValue) == values.end())
        {
            values.insert(values.begin(), feat.currentValue);
        }

        std::vector<uint32_t> uniqueValues;
        uniqueValues.reserve(values.size());
        for (const uint32_t v : values)
        {
            if (std::find(uniqueValues.begin(), uniqueValues.end(), v) == uniqueValues.end())
            {
                uniqueValues.push_back(v);
            }
        }
        return uniqueValues;
    }

    struct LaunchArgs
    {
        bool hostedMode = false;
        DWORD runnerPid = 0;
        std::wstring pipeName;
    };

    bool TryParseDword(std::wstring_view text, DWORD& outValue) noexcept
    {
        if (text.empty())
        {
            return false;
        }
        uint64_t acc = 0;
        for (const wchar_t ch : text)
        {
            if (ch < L'0' || ch > L'9')
            {
                return false;
            }
            acc = acc * 10 + static_cast<uint64_t>(ch - L'0');
            if (acc > (std::numeric_limits<DWORD>::max)())
            {
                return false;
            }
        }
        if (acc == 0)
        {
            return false;
        }
        outValue = static_cast<DWORD>(acc);
        return true;
    }

    LaunchArgs ParseCommandLine()
    {
        LaunchArgs args;
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv == nullptr)
        {
            return args;
        }
        const auto freeArgv = wil::scope_exit([argv]() noexcept { LocalFree(argv); });

        if (argc >= 3)
        {
            DWORD pid = 0;
            if (TryParseDword(argv[1], pid) && argv[2][0] != L'\0')
            {
                args.hostedMode = true;
                args.runnerPid = pid;
                std::wstring pipeName = argv[2];
                constexpr std::wstring_view kPipePrefix = L"\\\\.\\pipe\\";
                if (pipeName.size() > kPipePrefix.size() &&
                    _wcsnicmp(pipeName.c_str(), kPipePrefix.data(), kPipePrefix.size()) == 0)
                {
                    pipeName.erase(0, kPipePrefix.size());
                }
                args.pipeName = std::move(pipeName);
            }
        }
        return args;
    }

    struct ThemePalette
    {
        ImVec4 windowBg;
        ImVec4 cardBg;
        ImVec4 border;
        ImVec4 textPrimary;
        ImVec4 textSecondary;
        ImVec4 accent;
        ImVec4 accentHover;
        ImVec4 accentActive;
        ImVec4 pillDdcBg;
        ImVec4 pillWmiBg;
        ImVec4 pillText;
        ImVec4 badgeBg;
        ImVec4 controlBg;
        ImVec4 controlHover;
        ImVec4 controlActive;
    };

    ImVec4 GetSystemAccentVec4(bool darkMode) noexcept
    {
        try
        {
            const auto c = WindowsColors::get_accent_color();
            return ImVec4(c.R / 255.0f, c.G / 255.0f, c.B / 255.0f, 1.0f);
        }
        catch (...)
        {
            return darkMode ? ImVec4(0.376f, 0.722f, 1.0f, 1.0f) : ImVec4(0.0f, 0.404f, 0.753f, 1.0f);
        }
    }

    ThemePalette BuildPalette(bool darkMode) noexcept
    {
        const ImVec4 accent = GetSystemAccentVec4(darkMode);
        const ImVec4 accentHover(
            std::min(1.0f, accent.x + 0.08f),
            std::min(1.0f, accent.y + 0.08f),
            std::min(1.0f, accent.z + 0.08f),
            1.0f);
        const ImVec4 accentActive(
            std::max(0.0f, accent.x - 0.08f),
            std::max(0.0f, accent.y - 0.08f),
            std::max(0.0f, accent.z - 0.08f),
            1.0f);

        if (darkMode)
        {
            return ThemePalette{
                .windowBg = ImVec4(0.125f, 0.125f, 0.133f, 1.0f),
                .cardBg = ImVec4(0.165f, 0.165f, 0.176f, 1.0f),
                .border = ImVec4(0.255f, 0.255f, 0.275f, 1.0f),
                .textPrimary = ImVec4(0.953f, 0.953f, 0.961f, 1.0f),
                .textSecondary = ImVec4(0.651f, 0.651f, 0.690f, 1.0f),
                .accent = accent,
                .accentHover = accentHover,
                .accentActive = accentActive,
                .pillDdcBg = ImVec4(0.122f, 0.314f, 0.478f, 1.0f),
                .pillWmiBg = ImVec4(0.157f, 0.369f, 0.247f, 1.0f),
                .pillText = ImVec4(0.94f, 0.96f, 0.99f, 1.0f),
                .badgeBg = ImVec4(0.235f, 0.235f, 0.259f, 1.0f),
                .controlBg = ImVec4(0.212f, 0.212f, 0.227f, 1.0f),
                .controlHover = ImVec4(0.267f, 0.267f, 0.286f, 1.0f),
                .controlActive = ImVec4(0.180f, 0.180f, 0.196f, 1.0f)
            };
        }

        return ThemePalette{
            .windowBg = ImVec4(0.953f, 0.953f, 0.961f, 1.0f),
            .cardBg = ImVec4(1.000f, 1.000f, 1.000f, 1.0f),
            .border = ImVec4(0.831f, 0.831f, 0.859f, 1.0f),
            .textPrimary = ImVec4(0.098f, 0.098f, 0.118f, 1.0f),
            .textSecondary = ImVec4(0.412f, 0.412f, 0.451f, 1.0f),
            .accent = accent,
            .accentHover = accentHover,
            .accentActive = accentActive,
            .pillDdcBg = ImVec4(0.075f, 0.388f, 0.651f, 1.0f),
            .pillWmiBg = ImVec4(0.133f, 0.486f, 0.278f, 1.0f),
            .pillText = ImVec4(1.0f, 1.0f, 1.0f, 1.0f),
            .badgeBg = ImVec4(0.902f, 0.902f, 0.925f, 1.0f),
            .controlBg = ImVec4(0.918f, 0.918f, 0.933f, 1.0f),
            .controlHover = ImVec4(0.863f, 0.863f, 0.886f, 1.0f),
            .controlActive = ImVec4(0.816f, 0.816f, 0.843f, 1.0f)
        };
    }

    struct AppState
    {
        HINSTANCE hInstance = nullptr;
        HWND hwnd = nullptr;
        wil::com_ptr<ID3D11Device> d3dDevice;
        wil::com_ptr<ID3D11DeviceContext> d3dContext;
        wil::com_ptr<IDXGISwapChain> swapChain;
        wil::com_ptr<ID3D11RenderTargetView> renderTargetView;

        bool hostedMode = false;
        bool visible = false;
        bool suppressInactiveHide = false;
        ULONGLONG lastTrayToggleTick = 0;

        UINT dpi = DPIAware::DEFAULT_DPI;
        bool darkMode = true;
        ThemePalette palette = BuildPalette(true);
        bool pendingStyleUpdate = true;
        bool occluded = false;
        UINT pendingResizeWidth = 0;
        UINT pendingResizeHeight = 0;
        float desiredLogicalHeight = 260.0f;
        POINT anchorCursorPt{};
        int activeFrames = kActiveBurstFrames;

        std::filesystem::path settingsPath;
        std::filesystem::path profilesPath;
        std::wstring exeDirectory;

        PowerDisplayCore::PowerDisplaySettings settings;
        std::vector<PowerDisplayCore::PowerDisplayProfile> profiles;
        int selectedProfileIndex = -1;
        bool showSaveProfileForm = false;
        bool focusSaveProfileInput = false;
        std::array<char, 128> saveProfileNameBuf{};

        std::vector<PowerDisplayCore::MonitorState> uiMonitors;
        bool discovering = true;
        bool initialDiscoveryDone = false;
        uint64_t lastSnapshotSeq = 0;
        uint64_t lastAuthoritativeSeq = 0;
        uint64_t nextUserSeq = 1;
        std::unordered_map<std::wstring, uint64_t> pendingUserSeqs;

        std::wstring lastWheelKey;
        PowerDisplayCore::WheelDeltaAccumulator wheelAccumulator;

        bool trayIconAdded = false;
        HICON trayIconHandle = nullptr;

        PowerDisplayApp::HardwareWorker worker;
        PowerDisplayApp::IdentifyOverlay identifyOverlay;

        std::mutex pipeProfileMutex;
        std::deque<std::wstring> pendingPipeProfiles;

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

        style.WindowBorderSize = 1.0f;
        style.WindowRounding = 0.0f;
        style.ChildRounding = 8.0f;
        style.ChildBorderSize = 1.0f;
        style.FrameRounding = 5.0f;
        style.GrabRounding = 6.0f;
        style.PopupRounding = 6.0f;
        style.PopupBorderSize = 1.0f;
        style.WindowPadding = ImVec2(12.0f, 12.0f);
        style.FramePadding = ImVec2(8.0f, 4.0f);
        style.ItemSpacing = ImVec2(8.0f, 7.0f);
        style.ScrollbarSize = 10.0f;
        style.GrabMinSize = 12.0f;

        style.Colors[ImGuiCol_WindowBg] = state.palette.windowBg;
        style.Colors[ImGuiCol_ChildBg] = state.palette.cardBg;
        style.Colors[ImGuiCol_PopupBg] = state.palette.cardBg;
        style.Colors[ImGuiCol_Border] = state.palette.border;
        style.Colors[ImGuiCol_Text] = state.palette.textPrimary;
        style.Colors[ImGuiCol_TextDisabled] = state.palette.textSecondary;
        style.Colors[ImGuiCol_FrameBg] = state.palette.controlBg;
        style.Colors[ImGuiCol_FrameBgHovered] = state.palette.controlHover;
        style.Colors[ImGuiCol_FrameBgActive] = state.palette.controlActive;
        style.Colors[ImGuiCol_Button] = state.palette.controlBg;
        style.Colors[ImGuiCol_ButtonHovered] = state.palette.controlHover;
        style.Colors[ImGuiCol_ButtonActive] = state.palette.controlActive;
        style.Colors[ImGuiCol_SliderGrab] = state.palette.accent;
        style.Colors[ImGuiCol_SliderGrabActive] = state.palette.accentActive;
        style.Colors[ImGuiCol_CheckMark] = state.palette.accent;
        style.Colors[ImGuiCol_Header] = state.palette.controlBg;
        style.Colors[ImGuiCol_HeaderHovered] = state.palette.controlHover;
        style.Colors[ImGuiCol_HeaderActive] = state.palette.accent;
        style.Colors[ImGuiCol_Separator] = state.palette.border;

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
            Logger::error("PowerDisplay: D3D11CreateDeviceAndSwapChain failed: 0x{:08X}", static_cast<unsigned int>(hr));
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

    void EnsureConfigDirectoryExists(const AppState& state)
    {
        if (state.settingsPath.empty())
        {
            return;
        }
        std::error_code ec;
        std::filesystem::create_directories(state.settingsPath.parent_path(), ec);
    }

    void PersistSettings(const AppState& state)
    {
        g_lastSettingsSelfWriteMs.store(SteadyNowMs());
        if (PowerDisplayCore::SavePowerDisplaySettings(state.settings, state.settingsPath))
        {
            g_lastSettingsSelfWriteMs.store(SteadyNowMs());
        }
        else
        {
            Logger::warn(L"PowerDisplay: failed to save settings.json to {}", state.settingsPath.wstring());
        }
    }

    void PersistProfiles(const AppState& state)
    {
        g_lastProfilesSelfWriteMs.store(SteadyNowMs());
        if (PowerDisplayCore::SavePowerDisplayProfiles(state.profiles, state.profilesPath))
        {
            g_lastProfilesSelfWriteMs.store(SteadyNowMs());
        }
        else
        {
            Logger::warn(L"PowerDisplay: failed to save profiles.json to {}", state.profilesPath.wstring());
        }
    }

    void OpenSettingsJsonFile(AppState& state)
    {
        EnsureConfigDirectoryExists(state);
        std::error_code ec;
        if (!std::filesystem::exists(state.settingsPath, ec))
        {
            PersistSettings(state);
        }

        const HINSTANCE result = ShellExecuteW(
            state.hwnd,
            L"open",
            state.settingsPath.c_str(),
            nullptr,
            nullptr,
            SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32)
        {
            Logger::warn(L"PowerDisplay: ShellExecuteW failed for '{}' (code {})", state.settingsPath.wstring(), reinterpret_cast<INT_PTR>(result));
        }
    }

    HICON LoadTrayIconHandle(const AppState& state)
    {
        const int cx = GetSystemMetricsForDpi(SM_CXSMICON, state.dpi);
        const int cy = GetSystemMetricsForDpi(SM_CYSMICON, state.dpi);

        if (!state.exeDirectory.empty())
        {
            const auto iconPath = std::filesystem::path(state.exeDirectory) / L"Assets" / L"PowerDisplay" / L"PowerDisplay.ico";
            std::error_code ec;
            if (std::filesystem::exists(iconPath, ec))
            {
                HICON icon = static_cast<HICON>(LoadImageW(
                    nullptr,
                    iconPath.c_str(),
                    IMAGE_ICON,
                    cx,
                    cy,
                    LR_LOADFROMFILE));
                if (icon != nullptr)
                {
                    return icon;
                }
            }
        }

        HICON resIcon = static_cast<HICON>(LoadImageW(
            state.hInstance,
            MAKEINTRESOURCEW(IDI_POWERDISPLAY),
            IMAGE_ICON,
            cx,
            cy,
            LR_DEFAULTCOLOR));
        if (resIcon != nullptr)
        {
            return resIcon;
        }

        return LoadIconW(nullptr, IDI_APPLICATION);
    }

    void RemoveTrayIcon(AppState& state) noexcept
    {
        if (state.trayIconAdded && state.hwnd != nullptr)
        {
            NOTIFYICONDATAW nid{};
            nid.cbSize = sizeof(nid);
            nid.hWnd = state.hwnd;
            nid.uID = kTrayIconId;
            Shell_NotifyIconW(NIM_DELETE, &nid);
            state.trayIconAdded = false;
        }
        if (state.trayIconHandle != nullptr)
        {
            DestroyIcon(state.trayIconHandle);
            state.trayIconHandle = nullptr;
        }
    }

    void SyncTrayIcon(AppState& state, bool forceReAdd = false)
    {
        if (!state.settings.showSystemTrayIcon)
        {
            RemoveTrayIcon(state);
            return;
        }

        if (state.trayIconAdded && !forceReAdd)
        {
            return;
        }

        if (state.trayIconAdded)
        {
            RemoveTrayIcon(state);
        }

        state.trayIconHandle = LoadTrayIconHandle(state);

        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = state.hwnd;
        nid.uID = kTrayIconId;
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        nid.uCallbackMessage = WM_APP_TRAY_ICON;
        nid.hIcon = state.trayIconHandle;
        wcscpy_s(nid.szTip, L"Power Display");

        if (Shell_NotifyIconW(NIM_ADD, &nid))
        {
            state.trayIconAdded = true;
        }
        else
        {
            Logger::warn("PowerDisplay: Shell_NotifyIconW(NIM_ADD) failed: {}", GetLastError());
            if (state.trayIconHandle != nullptr)
            {
                DestroyIcon(state.trayIconHandle);
                state.trayIconHandle = nullptr;
            }
        }
    }

    RECT ComputeAnchoredRect(const AppState& state, POINT cursorPt, float desiredLogicalHeight) noexcept
    {
        HMONITOR hMon = MonitorFromPoint(cursorPt, MONITOR_DEFAULTTONEAREST);
        UINT monDpi = state.dpi;
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (hMon == nullptr || !GetMonitorInfoW(hMon, &mi))
        {
            mi.rcWork = RECT{ 0, 0, 1920, 1040 };
        }
        else
        {
            DPIAware::GetScreenDPIForMonitor(hMon, monDpi);
        }

        const float scale = static_cast<float>(monDpi) / static_cast<float>(DPIAware::DEFAULT_DPI);
        const int margin = static_cast<int>(std::lround(kFlyoutEdgeMargin * scale));
        const int workW = std::max<int>(200, mi.rcWork.right - mi.rcWork.left);
        const int workH = std::max<int>(200, mi.rcWork.bottom - mi.rcWork.top);

        const int width = std::min(static_cast<int>(std::lround(kFlyoutLogicalWidth * scale)), std::max(240, workW - margin * 2));
        const int maxH = std::max(160, static_cast<int>(std::lround(workH * 0.85f)) - margin * 2);
        const int minH = std::min(maxH, static_cast<int>(std::lround(kFlyoutMinLogicalHeight * scale)));
        const int height = std::clamp(static_cast<int>(std::lround(desiredLogicalHeight * scale)), minH, maxH);

        int left = mi.rcWork.right - width - margin;
        int top = mi.rcWork.bottom - height - margin;
        left = std::clamp(left, static_cast<int>(mi.rcWork.left), static_cast<int>(mi.rcWork.right) - width);
        top = std::clamp(top, static_cast<int>(mi.rcWork.top), static_cast<int>(mi.rcWork.bottom) - height);

        return RECT{ left, top, left + width, top + height };
    }

    void UpdateFlyoutBounds(AppState& state, bool updateDpiFromAnchor)
    {
        if (updateDpiFromAnchor)
        {
            HMONITOR hMon = MonitorFromPoint(state.anchorCursorPt, MONITOR_DEFAULTTONEAREST);
            UINT newDpi = state.dpi;
            if (hMon != nullptr && SUCCEEDED(DPIAware::GetScreenDPIForMonitor(hMon, newDpi)) && newDpi != state.dpi)
            {
                state.dpi = newDpi;
                state.pendingStyleUpdate = true;
            }
        }

        const RECT rect = ComputeAnchoredRect(state, state.anchorCursorPt, state.desiredLogicalHeight);
        SetWindowPos(
            state.hwnd,
            HWND_TOPMOST,
            rect.left,
            rect.top,
            rect.right - rect.left,
            rect.bottom - rect.top,
            SWP_NOACTIVATE);
    }

    void ShowFlyout(AppState& state)
    {
        GetCursorPos(&state.anchorCursorPt);
        state.darkMode = WindowsColors::is_dark_mode();
        state.pendingStyleUpdate = true;
        ApplyWindowChrome(state.hwnd, state.darkMode);
        UpdateFlyoutBounds(state, true);

        state.visible = true;
        state.RequestFrames(kActiveBurstFrames);
        ShowWindow(state.hwnd, SW_SHOW);
        SetForegroundWindow(state.hwnd);
        SetFocus(state.hwnd);
    }

    void HideFlyout(AppState& state) noexcept
    {
        state.visible = false;
        state.showSaveProfileForm = false;
        if (state.hwnd != nullptr && IsWindow(state.hwnd))
        {
            ShowWindow(state.hwnd, SW_HIDE);
        }
    }

    void ToggleFlyout(AppState& state)
    {
        state.lastTrayToggleTick = GetTickCount64();
        if (state.visible)
        {
            if (state.hostedMode)
            {
                HideFlyout(state);
            }
            else
            {
                PostMessageW(state.hwnd, WM_CLOSE, 0, 0);
            }
        }
        else
        {
            ShowFlyout(state);
        }
    }

    void ApplyProfileByName(AppState& state, std::wstring_view profileName)
    {
        const std::wstring trimmed = TrimWide(profileName);
        if (trimmed.empty())
        {
            return;
        }

        for (size_t i = 0; i < state.profiles.size(); ++i)
        {
            if (IdsEqualInsensitive(state.profiles[i].name, trimmed))
            {
                state.selectedProfileIndex = static_cast<int>(i);
                state.worker.RequestApplyProfile(state.profiles[i]);
                state.RequestFrames();
                return;
            }
        }

        // Reload profiles once in case a newly edited profile hasn't debounced yet.
        state.profiles = PowerDisplayCore::LoadPowerDisplayProfiles(state.profilesPath);
        for (size_t i = 0; i < state.profiles.size(); ++i)
        {
            if (IdsEqualInsensitive(state.profiles[i].name, trimmed))
            {
                state.selectedProfileIndex = static_cast<int>(i);
                state.worker.RequestApplyProfile(state.profiles[i]);
                state.RequestFrames();
                return;
            }
        }

        Logger::warn(L"PowerDisplay: profile '{}' not found", trimmed);
    }

    void SaveCurrentAsProfile(AppState& state, const std::wstring& rawName)
    {
        const std::wstring name = TrimWide(rawName);
        if (name.empty())
        {
            return;
        }

        PowerDisplayCore::PowerDisplayProfile profile;
        profile.name = name;
        const std::wstring nowIso = Utf8ToWide(CurrentUtcIsoTimestamp());
        profile.lastModified = nowIso;

        for (const auto& mon : state.uiMonitors)
        {
            if (!IsControllable(mon))
            {
                continue;
            }
            PowerDisplayCore::ProfileMonitorSetting entry;
            entry.monitorId = mon.id;
            if (mon.brightness.supported)
            {
                entry.brightness = PowerDisplayCore::NormalizeToPercent(mon.brightness.currentValue, mon.brightness.maxValue);
            }
            if (mon.contrast.supported)
            {
                entry.contrast = PowerDisplayCore::NormalizeToPercent(mon.contrast.currentValue, mon.contrast.maxValue);
            }
            if (mon.volume.supported)
            {
                entry.volume = PowerDisplayCore::NormalizeToPercent(mon.volume.currentValue, mon.volume.maxValue);
            }
            if (mon.colorPreset.supported)
            {
                entry.colorTemperatureVcp = static_cast<int>(mon.colorPreset.currentValue);
            }
            profile.monitorSettings.push_back(std::move(entry));
        }

        int existingIndex = -1;
        int maxId = 0;
        for (size_t i = 0; i < state.profiles.size(); ++i)
        {
            maxId = std::max(maxId, state.profiles[i].id);
            if (IdsEqualInsensitive(state.profiles[i].name, name))
            {
                existingIndex = static_cast<int>(i);
            }
        }

        if (existingIndex >= 0)
        {
            profile.id = state.profiles[static_cast<size_t>(existingIndex)].id;
            profile.createdDate = state.profiles[static_cast<size_t>(existingIndex)].createdDate;
            state.profiles[static_cast<size_t>(existingIndex)] = std::move(profile);
            state.selectedProfileIndex = existingIndex;
        }
        else
        {
            profile.id = maxId + 1;
            profile.createdDate = nowIso;
            state.profiles.push_back(std::move(profile));
            state.selectedProfileIndex = static_cast<int>(state.profiles.size()) - 1;
        }

        EnsureConfigDirectoryExists(state);
        PersistProfiles(state);
        state.saveProfileNameBuf.fill('\0');
        state.showSaveProfileForm = false;
        state.RequestFrames();
    }

    void SyncFromWorkerSnapshot(AppState& state)
    {
        const auto snapshot = state.worker.GetSnapshot();
        state.discovering = snapshot.discovering;
        state.initialDiscoveryDone = snapshot.initialDiscoveryDone;

        if (snapshot.snapshotSeq == state.lastSnapshotSeq)
        {
            state.RequestFrames(2);
            return;
        }

        const bool authoritative = (snapshot.authoritativeSyncSeq != state.lastAuthoritativeSeq);
        state.lastSnapshotSeq = snapshot.snapshotSeq;
        state.lastAuthoritativeSeq = snapshot.authoritativeSyncSeq;

        if (authoritative)
        {
            // Keep optimistic values only for controls with newer uncompleted user writes.
            std::unordered_map<std::wstring, PowerDisplayCore::VcpFeatureState> pendingOverrides;
            for (const auto& mon : state.uiMonitors)
            {
                constexpr uint8_t kCodes[] = {
                    PowerDisplayCore::kVcpBrightness,
                    PowerDisplayCore::kVcpContrast,
                    PowerDisplayCore::kVcpVolume,
                    PowerDisplayCore::kVcpColorPreset,
                    PowerDisplayCore::kVcpInputSource,
                    PowerDisplayCore::kVcpPowerMode
                };
                for (const uint8_t code : kCodes)
                {
                    const std::wstring key = PowerDisplayApp::HardwareWorker::MakeControlKey(mon.id, code);
                    const auto pendingIt = state.pendingUserSeqs.find(key);
                    if (pendingIt == state.pendingUserSeqs.end())
                    {
                        continue;
                    }
                    const auto doneIt = snapshot.completedSeqs.find(key);
                    if (doneIt == snapshot.completedSeqs.end() || doneIt->second < pendingIt->second)
                    {
                        if (const auto* feat = FindFeatureConst(mon, code))
                        {
                            pendingOverrides[key] = *feat;
                        }
                    }
                    else
                    {
                        state.pendingUserSeqs.erase(pendingIt);
                    }
                }
            }

            state.uiMonitors = snapshot.monitors;
            for (auto& mon : state.uiMonitors)
            {
                constexpr uint8_t kCodes[] = {
                    PowerDisplayCore::kVcpBrightness,
                    PowerDisplayCore::kVcpContrast,
                    PowerDisplayCore::kVcpVolume,
                    PowerDisplayCore::kVcpColorPreset,
                    PowerDisplayCore::kVcpInputSource,
                    PowerDisplayCore::kVcpPowerMode
                };
                for (const uint8_t code : kCodes)
                {
                    const std::wstring key = PowerDisplayApp::HardwareWorker::MakeControlKey(mon.id, code);
                    if (const auto it = pendingOverrides.find(key); it != pendingOverrides.end())
                    {
                        if (auto* feat = FindFeatureMutable(mon, code))
                        {
                            feat->currentValue = it->second.currentValue;
                            if (it->second.maxValue > 0)
                            {
                                feat->maxValue = it->second.maxValue;
                            }
                        }
                    }
                }
            }
        }
        else
        {
            for (auto& uiMon : state.uiMonitors)
            {
                const PowerDisplayCore::MonitorState* hwMon = nullptr;
                for (const auto& candidate : snapshot.monitors)
                {
                    if (IdsEqualInsensitive(candidate.id, uiMon.id))
                    {
                        hwMon = &candidate;
                        break;
                    }
                }
                if (hwMon == nullptr)
                {
                    continue;
                }

                constexpr uint8_t kCodes[] = {
                    PowerDisplayCore::kVcpBrightness,
                    PowerDisplayCore::kVcpContrast,
                    PowerDisplayCore::kVcpVolume,
                    PowerDisplayCore::kVcpColorPreset,
                    PowerDisplayCore::kVcpInputSource,
                    PowerDisplayCore::kVcpPowerMode
                };
                for (const uint8_t code : kCodes)
                {
                    const std::wstring key = PowerDisplayApp::HardwareWorker::MakeControlKey(uiMon.id, code);
                    const auto pendingIt = state.pendingUserSeqs.find(key);
                    if (pendingIt != state.pendingUserSeqs.end())
                    {
                        const auto doneIt = snapshot.completedSeqs.find(key);
                        if (doneIt == snapshot.completedSeqs.end() || doneIt->second < pendingIt->second)
                        {
                            continue;
                        }
                        state.pendingUserSeqs.erase(pendingIt);
                    }

                    const auto* hwFeat = FindFeatureConst(*hwMon, code);
                    auto* uiFeat = FindFeatureMutable(uiMon, code);
                    if (hwFeat != nullptr && uiFeat != nullptr)
                    {
                        uiFeat->currentValue = hwFeat->currentValue;
                        uiFeat->maxValue = hwFeat->maxValue;
                    }
                }
            }
        }

        state.RequestFrames();
    }

    void QueueScaledControlWrite(AppState& state, PowerDisplayCore::MonitorState& mon, uint8_t vcpCode, int newPercent)
    {
        const int clamped = std::clamp(newPercent, 0, 100);

        if (vcpCode == PowerDisplayCore::kVcpBrightness &&
            state.settings.linkedLevelsActive &&
            !IsMonitorExcluded(state.settings.excludedFromSyncMonitorIds, mon.id))
        {
            // Compute linked targets BEFORE updating source monitor's currentValue so delta is exact.
            const auto linkedTargets = PowerDisplayCore::PlanLinkedBrightness(
                state.uiMonitors,
                state.settings.excludedFromSyncMonitorIds,
                mon.id,
                clamped);

            for (const auto& [targetId, targetPercent] : linkedTargets)
            {
                for (auto& candidate : state.uiMonitors)
                {
                    if (IdsEqualInsensitive(candidate.id, targetId))
                    {
                        const uint32_t maxVal = candidate.brightness.maxValue > 0 ? candidate.brightness.maxValue : 100U;
                        candidate.brightness.currentValue = PowerDisplayCore::ScaleFromPercent(targetPercent, maxVal);
                        const uint64_t seq = state.nextUserSeq++;
                        state.pendingUserSeqs[PowerDisplayApp::HardwareWorker::MakeControlKey(candidate.id, PowerDisplayCore::kVcpBrightness)] = seq;
                        state.worker.RequestSetVcpPercent(candidate.id, PowerDisplayCore::kVcpBrightness, targetPercent, seq);
                        break;
                    }
                }
            }
        }

        if (auto* feat = FindFeatureMutable(mon, vcpCode))
        {
            const uint32_t maxVal = feat->maxValue > 0 ? feat->maxValue : 100U;
            feat->currentValue = PowerDisplayCore::ScaleFromPercent(clamped, maxVal);
        }

        const uint64_t seq = state.nextUserSeq++;
        state.pendingUserSeqs[PowerDisplayApp::HardwareWorker::MakeControlKey(mon.id, vcpCode)] = seq;
        state.worker.RequestSetVcpPercent(mon.id, vcpCode, clamped, seq);
        state.RequestFrames();
    }

    void QueueRawControlWrite(AppState& state, PowerDisplayCore::MonitorState& mon, uint8_t vcpCode, uint32_t rawValue)
    {
        if (auto* feat = FindFeatureMutable(mon, vcpCode))
        {
            feat->currentValue = rawValue;
        }
        const uint64_t seq = state.nextUserSeq++;
        state.pendingUserSeqs[PowerDisplayApp::HardwareWorker::MakeControlKey(mon.id, vcpCode)] = seq;
        state.worker.RequestSetVcpRaw(mon.id, vcpCode, rawValue, seq);
        state.RequestFrames();
    }

    void ShowTrayContextMenu(AppState& state)
    {
        HMENU menu = CreatePopupMenu();
        if (menu == nullptr)
        {
            return;
        }
        const auto destroyMenu = wil::scope_exit([menu]() noexcept { DestroyMenu(menu); });

        AppendMenuW(menu, MF_STRING, kMenuShowFlyout, L"Show Power Display");
        AppendMenuW(menu, MF_STRING, kMenuRefreshMonitors, L"Refresh Monitors");

        HMENU profilesSubmenu = CreatePopupMenu();
        if (profilesSubmenu != nullptr)
        {
            if (state.profiles.empty())
            {
                AppendMenuW(profilesSubmenu, MF_STRING | MF_GRAYED, 0, L"(No saved profiles)");
            }
            else
            {
                const size_t count = std::min<size_t>(state.profiles.size(), kMenuMaxProfiles);
                for (size_t i = 0; i < count; ++i)
                {
                    AppendMenuW(profilesSubmenu, MF_STRING, static_cast<UINT_PTR>(kMenuProfileBase) + i, state.profiles[i].name.c_str());
                }
            }
            AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(profilesSubmenu), L"Profiles");
        }

        AppendMenuW(menu, MF_STRING, kMenuIdentifyMonitors, L"Identify Monitors");
        AppendMenuW(menu, MF_STRING, kMenuEditSettings, L"Edit settings.json");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kMenuExit, L"Exit");

        POINT pt{};
        GetCursorPos(&pt);

        state.suppressInactiveHide = true;
        SetForegroundWindow(state.hwnd);
        const UINT cmd = static_cast<UINT>(TrackPopupMenuEx(
            menu,
            TPM_RIGHTBUTTON | TPM_NONOTIFY | TPM_RETURNCMD,
            pt.x,
            pt.y,
            state.hwnd,
            nullptr));
        PostMessageW(state.hwnd, WM_NULL, 0, 0);
        state.suppressInactiveHide = false;

        if (cmd == kMenuShowFlyout)
        {
            ShowFlyout(state);
        }
        else if (cmd == kMenuRefreshMonitors)
        {
            state.worker.RequestDiscover(state.settings.maxCompatibilityMode, false, false);
            state.RequestFrames();
        }
        else if (cmd == kMenuIdentifyMonitors)
        {
            state.identifyOverlay.Show(state.uiMonitors, state.hInstance, state.darkMode);
        }
        else if (cmd == kMenuEditSettings)
        {
            OpenSettingsJsonFile(state);
        }
        else if (cmd == kMenuExit)
        {
            PostMessageW(state.hwnd, WM_CLOSE, 0, 0);
        }
        else if (cmd >= kMenuProfileBase && cmd < kMenuProfileBase + kMenuMaxProfiles)
        {
            const size_t idx = static_cast<size_t>(cmd - kMenuProfileBase);
            if (idx < state.profiles.size())
            {
                state.selectedProfileIndex = static_cast<int>(idx);
                state.worker.RequestApplyProfile(state.profiles[idx]);
                state.RequestFrames();
            }
        }
    }

    void RenderScaledSlider(
        AppState& state,
        PowerDisplayCore::MonitorState& mon,
        const char* label,
        const char* idSuffix,
        uint8_t vcpCode,
        PowerDisplayCore::VcpFeatureState& feat)
    {
        const float scale = state.GetDpiScale();
        int percent = PowerDisplayCore::NormalizeToPercent(feat.currentValue, feat.maxValue);
        const int originalPercent = percent;

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(86.0f * scale);
        ImGui::SetNextItemWidth(-1.0f);

        const std::string widgetId = std::format("##{}_{}", idSuffix, WideToUtf8(mon.id));
        const bool changed = ImGui::SliderInt(widgetId.c_str(), &percent, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp);

        if (ImGui::IsItemHovered())
        {
            ImGuiIO& io = ImGui::GetIO();
            if (io.MouseWheel != 0.0f)
            {
                const std::wstring wheelKey = PowerDisplayApp::HardwareWorker::MakeControlKey(mon.id, vcpCode);
                if (state.lastWheelKey != wheelKey)
                {
                    state.lastWheelKey = wheelKey;
                    state.wheelAccumulator.Reset();
                }
                state.wheelAccumulator.SetIncrement(state.settings.mouseWheelIncrement);
                const int rawDelta = static_cast<int>(std::lround(io.MouseWheel * static_cast<float>(WHEEL_DELTA)));
                const int deltaPercent = state.wheelAccumulator.AddDelta(rawDelta);
                if (deltaPercent != 0)
                {
                    QueueScaledControlWrite(state, mon, vcpCode, originalPercent + deltaPercent);
                }
                io.MouseWheel = 0.0f;
            }
        }

        if (changed && percent != originalPercent)
        {
            QueueScaledControlWrite(state, mon, vcpCode, percent);
        }
    }

    void RenderDiscreteCombo(
        AppState& state,
        PowerDisplayCore::MonitorState& mon,
        const char* label,
        const char* idSuffix,
        uint8_t vcpCode,
        const PowerDisplayCore::VcpFeatureState& feat)
    {
        const float scale = state.GetDpiScale();
        const auto choices = BuildDiscreteChoices(feat);
        const std::string currentLabel = WideToUtf8(PowerDisplayCore::GetVcpValueName(vcpCode, feat.currentValue));

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(86.0f * scale);
        ImGui::SetNextItemWidth(-1.0f);

        const std::string comboId = std::format("##{}_{}", idSuffix, WideToUtf8(mon.id));
        if (ImGui::BeginCombo(comboId.c_str(), currentLabel.c_str()))
        {
            for (const uint32_t value : choices)
            {
                const bool selected = (value == feat.currentValue);
                const std::string itemLabel = WideToUtf8(PowerDisplayCore::GetVcpValueName(vcpCode, value));
                const std::string fullItemLabel = std::format("{}##{}", itemLabel, value);
                if (ImGui::Selectable(fullItemLabel.c_str(), selected))
                {
                    if (!selected)
                    {
                        QueueRawControlWrite(state, mon, vcpCode, value);
                    }
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
    }

    void RenderMonitorCard(AppState& state, PowerDisplayCore::MonitorState& mon, size_t index)
    {
        const float scale = state.GetDpiScale();
        const std::string childId = std::format("##mon_card_{}", index);
        const ImGuiChildFlags childFlags = ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY;

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f * scale, 9.0f * scale));
        if (ImGui::BeginChild(childId.c_str(), ImVec2(0.0f, 0.0f), childFlags))
        {
            std::wstring nameWide = mon.friendlyName;
            if (nameWide.empty())
            {
                nameWide = mon.deviceName.empty() ? std::format(L"Display {}", mon.displayIndex > 0 ? mon.displayIndex : static_cast<int>(index + 1)) : mon.deviceName;
            }
            const std::string nameUtf8 = WideToUtf8(nameWide);
            const std::string indexBadge = std::format("#{}", mon.displayIndex > 0 ? mon.displayIndex : static_cast<int>(index + 1));
            const char* backendLabel = (mon.backend == PowerDisplayCore::MonitorBackend::DdcCi) ? "DDC/CI"
                : ((mon.backend == PowerDisplayCore::MonitorBackend::Wmi) ? "WMI" : "N/A");
            const ImVec4 pillColor = (mon.backend == PowerDisplayCore::MonitorBackend::DdcCi) ? state.palette.pillDdcBg
                : ((mon.backend == PowerDisplayCore::MonitorBackend::Wmi) ? state.palette.pillWmiBg : state.palette.badgeBg);

            // Card header: #N badge + friendly name + DDC/CI or WMI pill.
            ImGui::PushStyleColor(ImGuiCol_Button, state.palette.badgeBg);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, state.palette.badgeBg);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, state.palette.badgeBg);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f * scale, 2.0f * scale));
            ImGui::SmallButton(indexBadge.c_str());
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(3);

            ImGui::SameLine();

            const float pillTextW = ImGui::CalcTextSize(backendLabel).x;
            const float pillW = pillTextW + 14.0f * scale;
            const float availRight = ImGui::GetContentRegionAvail().x;
            const float nameMaxW = std::max(60.0f * scale, availRight - pillW - 8.0f * scale);

            ImGui::AlignTextToFramePadding();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + nameMaxW);
            ImGui::TextUnformatted(nameUtf8.c_str());
            ImGui::PopTextWrapPos();

            ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - pillW);
            ImGui::PushStyleColor(ImGuiCol_Button, pillColor);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pillColor);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, pillColor);
            ImGui::PushStyleColor(ImGuiCol_Text, state.palette.pillText);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7.0f * scale, 2.0f * scale));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f * scale);
            ImGui::SmallButton(backendLabel);
            ImGui::PopStyleVar(2);
            ImGui::PopStyleColor(4);

            ImGui::Spacing();

            if (mon.brightness.supported)
            {
                RenderScaledSlider(state, mon, "Brightness", "bri", PowerDisplayCore::kVcpBrightness, mon.brightness);
            }
            if (mon.contrast.supported)
            {
                RenderScaledSlider(state, mon, "Contrast", "con", PowerDisplayCore::kVcpContrast, mon.contrast);
            }
            if (mon.volume.supported)
            {
                RenderScaledSlider(state, mon, "Volume", "vol", PowerDisplayCore::kVcpVolume, mon.volume);
            }
            if (mon.colorPreset.supported)
            {
                RenderDiscreteCombo(state, mon, "Color", "clr", PowerDisplayCore::kVcpColorPreset, mon.colorPreset);
            }
            if (mon.inputSource.supported)
            {
                RenderDiscreteCombo(state, mon, "Input", "inp", PowerDisplayCore::kVcpInputSource, mon.inputSource);
            }
            if (mon.powerMode.supported)
            {
                RenderDiscreteCombo(state, mon, "Power", "pwr", PowerDisplayCore::kVcpPowerMode, mon.powerMode);
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
    }

    float RenderFlyoutUi(AppState& state)
    {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const float scale = state.GetDpiScale();

        ImGui::SetNextWindowPos(viewport->Pos);
        ImGui::SetNextWindowSize(viewport->Size);
        constexpr ImGuiWindowFlags kRootFlags =
            ImGuiWindowFlags_NoDecoration |
            ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoBringToFrontOnFocus |
            ImGuiWindowFlags_NoScrollbar |
            ImGuiWindowFlags_NoScrollWithMouse;

        float measuredContentHeight = kFlyoutMinLogicalHeight;

        if (ImGui::Begin("PowerDisplayRoot", nullptr, kRootFlags))
        {
            const ImVec2 startScreenPos = ImGui::GetCursorScreenPos();

            size_t controllableCount = 0;
            for (const auto& mon : state.uiMonitors)
            {
                if (IsControllable(mon))
                {
                    ++controllableCount;
                }
            }

            // Header bar.
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Power Display");

            // Right-aligned header actions.
            const float btnSpacing = ImGui::GetStyle().ItemSpacing.x;
            const float padX = ImGui::GetStyle().FramePadding.x * 2.0f;
            float rightControlsWidth = ImGui::CalcTextSize("Refresh").x + padX + btnSpacing + ImGui::CalcTextSize("JSON").x + padX;
            if (state.settings.showIdentifyMonitorsButton)
            {
                rightControlsWidth += ImGui::CalcTextSize("Identify").x + padX + btnSpacing;
            }
            if (controllableCount >= 2)
            {
                rightControlsWidth += ImGui::GetFrameHeight() + ImGui::CalcTextSize("Link").x + ImGui::GetStyle().ItemInnerSpacing.x + btnSpacing;
            }

            const float desiredX = ImGui::GetWindowContentRegionMax().x - rightControlsWidth;
            if (desiredX > ImGui::GetCursorPosX() + 6.0f * scale)
            {
                ImGui::SameLine(desiredX);
            }
            else
            {
                ImGui::SameLine();
            }

            if (controllableCount >= 2)
            {
                bool linked = state.settings.linkedLevelsActive;
                if (ImGui::Checkbox("Link", &linked))
                {
                    state.settings.linkedLevelsActive = linked;
                    EnsureConfigDirectoryExists(state);
                    PersistSettings(state);
                }
                ImGui::SameLine();
            }

            if (ImGui::Button("Refresh"))
            {
                state.worker.RequestDiscover(state.settings.maxCompatibilityMode, false, false);
                state.RequestFrames();
            }

            if (state.settings.showIdentifyMonitorsButton)
            {
                ImGui::SameLine();
                if (ImGui::Button("Identify"))
                {
                    state.identifyOverlay.Show(state.uiMonitors, state.hInstance, state.darkMode);
                }
            }

            ImGui::SameLine();
            if (ImGui::Button("JSON"))
            {
                OpenSettingsJsonFile(state);
            }

            ImGui::Separator();

            // Profile switcher bar.
            if (state.settings.showProfileSwitcher)
            {
                const float applyW = ImGui::CalcTextSize("Apply").x + padX;
                const float saveBtnW = ImGui::CalcTextSize("Save Current").x + padX;
                const float comboW = std::max(80.0f * scale, ImGui::GetContentRegionAvail().x - applyW - saveBtnW - btnSpacing * 2.0f);

                if (state.selectedProfileIndex >= static_cast<int>(state.profiles.size()))
                {
                    state.selectedProfileIndex = state.profiles.empty() ? -1 : 0;
                }
                if (state.selectedProfileIndex < 0 && !state.profiles.empty())
                {
                    state.selectedProfileIndex = 0;
                }

                const std::string preview = (state.selectedProfileIndex >= 0 && state.selectedProfileIndex < static_cast<int>(state.profiles.size()))
                    ? WideToUtf8(state.profiles[static_cast<size_t>(state.selectedProfileIndex)].name)
                    : "No profiles";

                ImGui::SetNextItemWidth(comboW);
                if (ImGui::BeginCombo("##profiles_combo", preview.c_str()))
                {
                    for (size_t i = 0; i < state.profiles.size(); ++i)
                    {
                        const bool isSelected = (static_cast<int>(i) == state.selectedProfileIndex);
                        const std::string label = std::format("{}##prof_{}", WideToUtf8(state.profiles[i].name), i);
                        if (ImGui::Selectable(label.c_str(), isSelected))
                        {
                            state.selectedProfileIndex = static_cast<int>(i);
                        }
                        if (isSelected)
                        {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }

                ImGui::SameLine();
                const bool canApply = (state.selectedProfileIndex >= 0 && state.selectedProfileIndex < static_cast<int>(state.profiles.size()));
                if (!canApply)
                {
                    ImGui::BeginDisabled();
                }
                if (ImGui::Button("Apply") && canApply)
                {
                    state.worker.RequestApplyProfile(state.profiles[static_cast<size_t>(state.selectedProfileIndex)]);
                    state.RequestFrames();
                }
                if (!canApply)
                {
                    ImGui::EndDisabled();
                }

                ImGui::SameLine();
                if (ImGui::Button("Save Current"))
                {
                    state.showSaveProfileForm = !state.showSaveProfileForm;
                    if (state.showSaveProfileForm)
                    {
                        state.saveProfileNameBuf.fill('\0');
                        state.focusSaveProfileInput = true;
                    }
                }

                if (state.showSaveProfileForm)
                {
                    const float okW = ImGui::CalcTextSize("Save").x + padX;
                    const float cancelW = ImGui::CalcTextSize("Cancel").x + padX;
                    const float inputW = std::max(80.0f * scale, ImGui::GetContentRegionAvail().x - okW - cancelW - btnSpacing * 2.0f);

                    if (state.focusSaveProfileInput)
                    {
                        ImGui::SetKeyboardFocusHere();
                        state.focusSaveProfileInput = false;
                    }
                    ImGui::SetNextItemWidth(inputW);
                    const bool enterPressed = ImGui::InputTextWithHint(
                        "##new_profile_name",
                        "Profile name",
                        state.saveProfileNameBuf.data(),
                        state.saveProfileNameBuf.size(),
                        ImGuiInputTextFlags_EnterReturnsTrue);

                    ImGui::SameLine();
                    if (ImGui::Button("Save") || enterPressed)
                    {
                        SaveCurrentAsProfile(state, Utf8ToWide(state.saveProfileNameBuf.data()));
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Cancel"))
                    {
                        state.showSaveProfileForm = false;
                        state.saveProfileNameBuf.fill('\0');
                    }
                }

                ImGui::Separator();
            }

            // Content body: measure desired height naturally; scroll only if clamped to work area height.
            const float bodyTopY = ImGui::GetCursorPosY();
            float desiredBodyLogicalHeight = 84.0f;

            if (state.discovering && controllableCount == 0 && !state.initialDiscoveryDone)
            {
                const int dots = static_cast<int>(GetTickCount64() / 350ULL) % 4;
                std::string text = "Scanning monitors";
                text.append(static_cast<size_t>(dots), '.');
                ImGui::Spacing();
                ImGui::TextColored(state.palette.textSecondary, "%s", text.c_str());
                desiredBodyLogicalHeight = 58.0f;
            }
            else if (controllableCount == 0)
            {
                ImGui::Spacing();
                if (!state.uiMonitors.empty())
                {
                    ImGui::TextColored(state.palette.textSecondary, "Detected monitors:");
                    for (size_t i = 0; i < state.uiMonitors.size(); ++i)
                    {
                        const auto& mon = state.uiMonitors[i];
                        const std::wstring name = mon.friendlyName.empty() ? mon.deviceName : mon.friendlyName;
                        const int idx = mon.displayIndex > 0 ? mon.displayIndex : static_cast<int>(i + 1);
                        ImGui::BulletText("#%d  %s", idx, WideToUtf8(name).c_str());
                    }
                    ImGui::Spacing();
                }

                ImGui::TextWrapped("No DDC/CI or WMI brightness controls detected");
                ImGui::Spacing();

                if (ImGui::Button("Refresh##empty_refresh"))
                {
                    state.worker.RequestDiscover(state.settings.maxCompatibilityMode, false, false);
                    state.RequestFrames();
                }
                ImGui::SameLine();
                bool maxCompat = state.settings.maxCompatibilityMode;
                if (ImGui::Checkbox("Max Compatibility Mode", &maxCompat))
                {
                    state.settings.maxCompatibilityMode = maxCompat;
                    EnsureConfigDirectoryExists(state);
                    PersistSettings(state);
                    state.worker.RequestDiscover(state.settings.maxCompatibilityMode, false, false);
                    state.RequestFrames();
                }

                desiredBodyLogicalHeight = (ImGui::GetCursorPosY() - bodyTopY) / scale + 12.0f;
            }
            else
            {
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
                if (ImGui::BeginChild("##cards_scroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
                {
                    const ImVec2 cardsStart = ImGui::GetCursorScreenPos();
                    if (state.discovering)
                    {
                        ImGui::TextColored(state.palette.textSecondary, "Refreshing monitors...");
                    }

                    size_t cardIdx = 0;
                    for (auto& mon : state.uiMonitors)
                    {
                        if (!IsControllable(mon))
                        {
                            continue;
                        }
                        if (cardIdx > 0)
                        {
                            ImGui::Spacing();
                        }
                        RenderMonitorCard(state, mon, cardIdx);
                        ++cardIdx;
                    }

                    const float cardsHeightPx = ImGui::GetCursorScreenPos().y - cardsStart.y;
                    desiredBodyLogicalHeight = cardsHeightPx / scale + 4.0f;
                }
                ImGui::EndChild();
                ImGui::PopStyleVar();
                ImGui::PopStyleColor();
            }

            const float headerAndBarsPx = bodyTopY - ImGui::GetStyle().WindowPadding.y;
            measuredContentHeight = (headerAndBarsPx + ImGui::GetStyle().WindowPadding.y * 2.0f) / scale + desiredBodyLogicalHeight + 6.0f;
            (void)startScreenPos;
        }
        ImGui::End();

        return measuredContentHeight;
    }

    void RunPipeClientThread(
        const std::wstring& pipeName,
        HANDLE stopEvent,
        HWND notifyHwnd,
        AppState* state)
    {
        const std::wstring fullPipePath = std::format(L"\\\\.\\pipe\\{}", pipeName);
        const ULONGLONG deadline = GetTickCount64() + kPipeConnectTimeoutMs;

        wil::unique_hfile pipeHandle;
        while (WaitForSingleObject(stopEvent, 0) == WAIT_TIMEOUT)
        {
            HANDLE h = CreateFileW(
                fullPipePath.c_str(),
                GENERIC_READ,
                0,
                nullptr,
                OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED,
                nullptr);
            if (h != INVALID_HANDLE_VALUE)
            {
                pipeHandle.reset(h);
                break;
            }

            const DWORD err = GetLastError();
            const ULONGLONG now = GetTickCount64();
            if (now >= deadline)
            {
                Logger::warn(L"PowerDisplay: timed out connecting to named pipe '{}'", fullPipePath);
                return;
            }

            if (err == ERROR_PIPE_BUSY)
            {
                const DWORD remaining = static_cast<DWORD>(std::min<ULONGLONG>(deadline - now, 250ULL));
                WaitNamedPipeW(fullPipePath.c_str(), remaining);
            }
            else
            {
                WaitForSingleObject(stopEvent, 50);
            }
        }

        if (!pipeHandle.is_valid())
        {
            return;
        }

        Logger::info(L"PowerDisplay: connected to named pipe '{}'", fullPipePath);

        wil::unique_handle readEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!readEvent)
        {
            return;
        }

        std::array<BYTE, 4096> chunk{};
        std::vector<BYTE> pendingBytes;
        std::wstring lineBuffer;

        auto dispatchCommand = [notifyHwnd, state](std::wstring_view rawCmd) {
            const std::wstring cmd = TrimWide(rawCmd);
            if (cmd.empty())
            {
                return;
            }
            if (_wcsicmp(cmd.c_str(), CommonSharedConstants::POWER_DISPLAY_TOGGLE_MESSAGE) == 0)
            {
                PostMessageW(notifyHwnd, WM_APP_TOGGLE_FLYOUT, 0, 0);
            }
            else if (_wcsicmp(cmd.c_str(), CommonSharedConstants::POWER_DISPLAY_TERMINATE_APP_MESSAGE) == 0)
            {
                PostMessageW(notifyHwnd, WM_CLOSE, 0, 0);
            }
            else
            {
                const std::wstring_view prefix = CommonSharedConstants::POWER_DISPLAY_APPLY_PROFILE_MESSAGE;
                if (cmd.size() > prefix.size() + 1 &&
                    _wcsnicmp(cmd.c_str(), prefix.data(), prefix.size()) == 0 &&
                    cmd[prefix.size()] == L' ')
                {
                    const std::wstring profileName = TrimWide(std::wstring_view(cmd).substr(prefix.size() + 1));
                    if (!profileName.empty())
                    {
                        {
                            const std::lock_guard<std::mutex> lock(state->pipeProfileMutex);
                            state->pendingPipeProfiles.push_back(profileName);
                        }
                        PostMessageW(notifyHwnd, WM_APP_APPLY_PROFILE_PIPE, 0, 0);
                    }
                }
            }
        };

        for (;;)
        {
            ResetEvent(readEvent.get());
            OVERLAPPED ov{};
            ov.hEvent = readEvent.get();

            DWORD bytesRead = 0;
            BOOL ok = ReadFile(pipeHandle.get(), chunk.data(), static_cast<DWORD>(chunk.size()), &bytesRead, &ov);
            if (!ok)
            {
                const DWORD err = GetLastError();
                if (err == ERROR_IO_PENDING)
                {
                    HANDLE handles[2] = { stopEvent, readEvent.get() };
                    const DWORD waitRes = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
                    if (waitRes != WAIT_OBJECT_0 + 1)
                    {
                        CancelIoEx(pipeHandle.get(), &ov);
                        DWORD dummy = 0;
                        GetOverlappedResult(pipeHandle.get(), &ov, &dummy, TRUE);
                        break;
                    }
                    ok = GetOverlappedResult(pipeHandle.get(), &ov, &bytesRead, FALSE);
                    if (!ok)
                    {
                        const DWORD ovErr = GetLastError();
                        if (ovErr != ERROR_MORE_DATA)
                        {
                            break;
                        }
                    }
                }
                else if (err != ERROR_MORE_DATA)
                {
                    break;
                }
            }

            if (bytesRead > 0)
            {
                if (pendingBytes.size() + bytesRead > kMaxPipeAccumulatorBytes)
                {
                    pendingBytes.clear();
                    lineBuffer.clear();
                }
                pendingBytes.insert(pendingBytes.end(), chunk.data(), chunk.data() + bytesRead);

                const size_t wcharCount = pendingBytes.size() / sizeof(wchar_t);
                if (wcharCount > 0)
                {
                    const size_t consumedBytes = wcharCount * sizeof(wchar_t);
                    lineBuffer.append(reinterpret_cast<const wchar_t*>(pendingBytes.data()), wcharCount);
                    pendingBytes.erase(pendingBytes.begin(), pendingBytes.begin() + static_cast<ptrdiff_t>(consumedBytes));

                    size_t nlPos = 0;
                    while ((nlPos = lineBuffer.find(L'\n')) != std::wstring::npos)
                    {
                        const std::wstring_view line(lineBuffer.data(), nlPos);
                        dispatchCommand(line);
                        lineBuffer.erase(0, nlPos + 1);
                    }
                }
            }
            else if (ok)
            {
                break;
            }
        }
    }

    LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == WM_NCCREATE)
        {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            if (cs != nullptr && cs->lpCreateParams != nullptr)
            {
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        auto* state = reinterpret_cast<AppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (state != nullptr && ImGui::GetCurrentContext() != nullptr)
        {
            if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam))
            {
                state->RequestFrames();
                return 1;
            }
        }

        if (state == nullptr)
        {
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        if (g_taskbarCreatedMessage != 0 && msg == g_taskbarCreatedMessage)
        {
            SyncTrayIcon(*state, true);
            return 0;
        }

        switch (msg)
        {
        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED)
            {
                state->pendingResizeWidth = static_cast<UINT>(LOWORD(lParam));
                state->pendingResizeHeight = static_cast<UINT>(HIWORD(lParam));
                state->RequestFrames();
            }
            return 0;

        case WM_DPICHANGED:
        {
            const UINT newDpi = HIWORD(wParam);
            if (newDpi > 0 && newDpi != state->dpi)
            {
                state->dpi = newDpi;
                state->pendingStyleUpdate = true;
                SyncTrayIcon(*state, true);
            }
            if (const auto* suggested = reinterpret_cast<const RECT*>(lParam))
            {
                SetWindowPos(
                    hwnd,
                    nullptr,
                    suggested->left,
                    suggested->top,
                    suggested->right - suggested->left,
                    suggested->bottom - suggested->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            state->RequestFrames();
            return 0;
        }

        case WM_SETTINGCHANGE:
        {
            const bool nowDark = WindowsColors::is_dark_mode();
            if (nowDark != state->darkMode)
            {
                state->darkMode = nowDark;
                state->pendingStyleUpdate = true;
                ApplyWindowChrome(hwnd, state->darkMode);
                state->RequestFrames();
            }
            return 0;
        }

        case WM_DISPLAYCHANGE:
        {
            const int delaySec = std::clamp(state->settings.monitorRefreshDelay, 1, 30);
            SetTimer(hwnd, kDisplayChangeTimerId, static_cast<UINT>(delaySec * 1000), nullptr);
            return 0;
        }

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && state->hostedMode && state->visible && !state->suppressInactiveHide)
            {
                const ULONGLONG elapsed = GetTickCount64() - state->lastTrayToggleTick;
                if (elapsed >= kTrayToggleSuppressMs)
                {
                    HideFlyout(*state);
                }
            }
            else if (LOWORD(wParam) != WA_INACTIVE)
            {
                state->RequestFrames();
            }
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE)
            {
                if (state->showSaveProfileForm)
                {
                    state->showSaveProfileForm = false;
                    state->saveProfileNameBuf.fill('\0');
                    state->RequestFrames();
                    return 0;
                }
                if (ImGui::GetCurrentContext() == nullptr || !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
                {
                    if (state->hostedMode)
                    {
                        HideFlyout(*state);
                    }
                    else
                    {
                        PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    }
                    return 0;
                }
            }
            break;

        case WM_TIMER:
            if (wParam == kDisplayChangeTimerId)
            {
                KillTimer(hwnd, kDisplayChangeTimerId);
                state->worker.RequestDiscover(state->settings.maxCompatibilityMode, false, false);
                state->RequestFrames();
                return 0;
            }
            if (wParam == kSettingsReloadTimerId)
            {
                KillTimer(hwnd, kSettingsReloadTimerId);
                const bool oldMaxCompat = state->settings.maxCompatibilityMode;
                const bool oldTray = state->settings.showSystemTrayIcon;
                state->settings = PowerDisplayCore::LoadPowerDisplaySettings(state->settingsPath);
                state->wheelAccumulator.SetIncrement(state->settings.mouseWheelIncrement);
                if (oldTray != state->settings.showSystemTrayIcon)
                {
                    SyncTrayIcon(*state);
                }
                if (oldMaxCompat != state->settings.maxCompatibilityMode)
                {
                    state->worker.RequestDiscover(state->settings.maxCompatibilityMode, false, false);
                }
                state->RequestFrames();
                return 0;
            }
            if (wParam == kProfilesReloadTimerId)
            {
                KillTimer(hwnd, kProfilesReloadTimerId);
                state->profiles = PowerDisplayCore::LoadPowerDisplayProfiles(state->profilesPath);
                if (state->selectedProfileIndex >= static_cast<int>(state->profiles.size()))
                {
                    state->selectedProfileIndex = state->profiles.empty() ? -1 : 0;
                }
                state->RequestFrames();
                return 0;
            }
            break;

        case WM_APP_TRAY_ICON:
        {
            const UINT mouseMsg = LOWORD(lParam);
            if (mouseMsg == WM_LBUTTONUP)
            {
                ToggleFlyout(*state);
                return 0;
            }
            if (mouseMsg == WM_RBUTTONUP || mouseMsg == WM_CONTEXTMENU)
            {
                ShowTrayContextMenu(*state);
                return 0;
            }
            return 0;
        }

        case WM_APP_TOGGLE_FLYOUT:
            ToggleFlyout(*state);
            return 0;

        case WM_APP_REQUEST_RESCAN:
            state->worker.RequestDiscover(state->settings.maxCompatibilityMode, false, false);
            state->RequestFrames();
            return 0;

        case WM_APP_APPLY_PROFILE_PIPE:
        {
            std::deque<std::wstring> batch;
            {
                const std::lock_guard<std::mutex> lock(state->pipeProfileMutex);
                batch.swap(state->pendingPipeProfiles);
            }
            for (const auto& name : batch)
            {
                ApplyProfileByName(*state, name);
            }
            return 0;
        }

        case PowerDisplayApp::WM_APP_HARDWARE_UPDATED:
            SyncFromWorkerSnapshot(*state);
            return 0;

        case WM_APP_SETTINGS_CHANGED:
            SetTimer(hwnd, kSettingsReloadTimerId, kFileDebounceMs, nullptr);
            return 0;

        case WM_APP_PROFILES_CHANGED:
            SetTimer(hwnd, kProfilesReloadTimerId, kFileDebounceMs, nullptr);
            return 0;

        case WM_MOUSEMOVE:
        case WM_MOUSEWHEEL:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
            state->RequestFrames();
            break;

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, kDisplayChangeTimerId);
            KillTimer(hwnd, kSettingsReloadTimerId);
            KillTimer(hwnd, kProfilesReloadTimerId);
            RemoveTrayIcon(*state);
            PostQuitMessage(0);
            return 0;

        default:
            break;
        }

        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int)
{
    DPIAware::EnableDPIAwarenessForThisProcess();

    wil::unique_mutex_nothrow singleInstanceMutex(CreateMutexW(nullptr, TRUE, kSingleInstanceMutexName));
    if (singleInstanceMutex && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        return 0;
    }

    LoggerHelpers::init_logger(L"PowerDisplay", L"PowerDisplay", LogSettings::powerDisplayLoggerName);

    const LaunchArgs args = ParseCommandLine();
    Logger::info(L"PowerDisplay starting (hostedMode={})", args.hostedMode);

    AppState state;
    state.hInstance = hInstance;
    state.hostedMode = args.hostedMode;
    state.exeDirectory = get_module_folderpath();
    state.settingsPath = PowerDisplayCore::GetPowerDisplaySettingsPath();
    state.profilesPath = PowerDisplayCore::GetPowerDisplayProfilesPath();

    EnsureConfigDirectoryExists(state);
    state.settings = PowerDisplayCore::LoadPowerDisplaySettings(state.settingsPath);
    state.profiles = PowerDisplayCore::LoadPowerDisplayProfiles(state.profilesPath);
    state.wheelAccumulator.SetIncrement(state.settings.mouseWheelIncrement);
    state.darkMode = WindowsColors::is_dark_mode();
    GetCursorPos(&state.anchorCursorPt);

    g_taskbarCreatedMessage = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_POWERDISPLAY));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWindowClassName;
    if (RegisterClassExW(&wc) == 0)
    {
        Logger::error("PowerDisplay: RegisterClassExW failed: {}", GetLastError());
        return 1;
    }

    const RECT initialRect = ComputeAnchoredRect(state, state.anchorCursorPt, state.desiredLogicalHeight);
    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        kWindowClassName,
        kWindowTitle,
        WS_POPUP,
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
        Logger::error("PowerDisplay: CreateWindowExW failed: {}", GetLastError());
        UnregisterClassW(kWindowClassName, hInstance);
        return 1;
    }
    state.hwnd = hwnd;

    DPIAware::GetScreenDPIForWindow(hwnd, state.dpi);
    ApplyWindowChrome(hwnd, state.darkMode);

    if (!CreateDeviceD3D(state))
    {
        CleanupDeviceD3D(state);
        DestroyWindow(hwnd);
        UnregisterClassW(kWindowClassName, hInstance);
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

    SyncTrayIcon(state);

    // Start dedicated hardware worker thread and trigger initial discovery immediately.
    state.worker.Start(hwnd);
    state.worker.RequestDiscover(state.settings.maxCompatibilityMode, true, state.settings.restoreSettingsOnStartup);

    if (!state.hostedMode)
    {
        ShowFlyout(state);
    }

    // Watch settings.json and profiles.json with 500 ms self-write suppression.
    std::unique_ptr<FileWatcher> settingsWatcher;
    std::unique_ptr<FileWatcher> profilesWatcher;
    if (!state.settingsPath.empty())
    {
        settingsWatcher = std::make_unique<FileWatcher>(
            state.settingsPath.wstring(),
            [hwnd]() {
                const int64_t elapsed = SteadyNowMs() - g_lastSettingsSelfWriteMs.load();
                if (elapsed >= 0 && elapsed < kSelfWriteSuppressionMs)
                {
                    return;
                }
                PostMessageW(hwnd, WM_APP_SETTINGS_CHANGED, 0, 0);
            });
    }
    if (!state.profilesPath.empty())
    {
        profilesWatcher = std::make_unique<FileWatcher>(
            state.profilesPath.wstring(),
            [hwnd]() {
                const int64_t elapsed = SteadyNowMs() - g_lastProfilesSelfWriteMs.load();
                if (elapsed >= 0 && elapsed < kSelfWriteSuppressionMs)
                {
                    return;
                }
                PostMessageW(hwnd, WM_APP_PROFILES_CHANGED, 0, 0);
            });
    }

    // Named events and optional parent Runner process monitoring.
    wil::unique_event_nothrow stopEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    wil::unique_event_nothrow toggleEvent(CreateEventW(nullptr, FALSE, FALSE, CommonSharedConstants::TOGGLE_POWER_DISPLAY_EVENT));
    wil::unique_event_nothrow terminateEvent(CreateEventW(nullptr, FALSE, FALSE, CommonSharedConstants::TERMINATE_POWER_DISPLAY_EVENT));
    wil::unique_event_nothrow refreshEvent(CreateEventW(nullptr, FALSE, FALSE, CommonSharedConstants::REFRESH_POWER_DISPLAY_MONITORS_EVENT));
    wil::unique_event_nothrow rescanEvent(CreateEventW(nullptr, FALSE, FALSE, CommonSharedConstants::RESCAN_POWER_DISPLAY_MONITORS_EVENT));
    wil::unique_handle runnerProcess;
    if (state.hostedMode && args.runnerPid != 0)
    {
        runnerProcess.reset(OpenProcess(SYNCHRONIZE, FALSE, args.runnerPid));
        if (!runnerProcess)
        {
            Logger::warn("PowerDisplay: OpenProcess(SYNCHRONIZE, {}) failed: {}", args.runnerPid, GetLastError());
        }
    }

    std::vector<HANDLE> waitHandles;
    if (stopEvent)
    {
        waitHandles.push_back(stopEvent.get());
    }
    if (toggleEvent)
    {
        waitHandles.push_back(toggleEvent.get());
    }
    if (terminateEvent)
    {
        waitHandles.push_back(terminateEvent.get());
    }
    if (refreshEvent)
    {
        waitHandles.push_back(refreshEvent.get());
    }
    if (rescanEvent)
    {
        waitHandles.push_back(rescanEvent.get());
    }
    if (runnerProcess)
    {
        waitHandles.push_back(runnerProcess.get());
    }

    std::thread eventThread([&waitHandles, &stopEvent, &toggleEvent, &terminateEvent, &refreshEvent, &rescanEvent, &runnerProcess, hwnd]() {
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
                Logger::info("PowerDisplay: received TERMINATE_POWER_DISPLAY_EVENT");
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
                break;
            }
            if (runnerProcess && signaled == runnerProcess.get())
            {
                Logger::info("PowerDisplay: parent Runner process exited");
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
                break;
            }
            if (toggleEvent && signaled == toggleEvent.get())
            {
                ResetEvent(toggleEvent.get());
                PostMessageW(hwnd, WM_APP_TOGGLE_FLYOUT, 0, 0);
            }
            else if ((refreshEvent && signaled == refreshEvent.get()) ||
                     (rescanEvent && signaled == rescanEvent.get()))
            {
                ResetEvent(signaled);
                PostMessageW(hwnd, WM_APP_REQUEST_RESCAN, 0, 0);
            }
        }
    });

    std::thread pipeThread;
    if (state.hostedMode && !args.pipeName.empty() && stopEvent)
    {
        pipeThread = std::thread([pipeName = args.pipeName, stopHandle = stopEvent.get(), hwnd, &state]() {
            RunPipeClientThread(pipeName, stopHandle, hwnd, &state);
        });
    }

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

        if (!state.visible || state.occluded || state.activeFrames <= 0)
        {
            const DWORD waitMs = !state.visible ? INFINITE : (state.occluded ? 100U : (state.discovering ? 120U : 250U));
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
            if (!state.visible || state.occluded || (!state.discovering && state.activeFrames <= 0))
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

        const float measuredHeight = RenderFlyoutUi(state);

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

        if (std::fabs(measuredHeight - state.desiredLogicalHeight) > 4.0f)
        {
            state.desiredLogicalHeight = measuredHeight;
            UpdateFlyoutBounds(state, false);
            state.RequestFrames(2);
        }

        if (state.activeFrames > 0)
        {
            --state.activeFrames;
        }
    }

    // Clean shutdown order.
    settingsWatcher.reset();
    profilesWatcher.reset();
    state.identifyOverlay.Dismiss();

    if (stopEvent)
    {
        SetEvent(stopEvent.get());
    }
    if (pipeThread.joinable())
    {
        pipeThread.join();
    }
    if (eventThread.joinable())
    {
        eventThread.join();
    }

    state.worker.Stop();

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    CleanupDeviceD3D(state);

    if (IsWindow(hwnd))
    {
        DestroyWindow(hwnd);
    }
    UnregisterClassW(kWindowClassName, hInstance);

    return 0;
}
