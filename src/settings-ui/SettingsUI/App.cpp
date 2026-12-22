#include "pch.h"

#include "App.h"
#include "RunnerLink.h"
#include "Theme.h"
#include "Views/Views.h"
#include "resource.h"

#include <common/Display/dpi_aware.h>
#include <common/SettingsAPI/FileWatcher.h>
#include <common/SettingsAPI/settings_helpers.h>
#include <common/interop/shared_constants.h>
#include <common/logger/logger.h>
#include <common/utils/process_path.h>
#include <common/version/version.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace SettingsGui::App
{
    namespace
    {
        constexpr wchar_t kWindowTitle[] = L"Tailored PowerToys — Settings Terminal";

        std::string_view LoadEmbeddedEnglishJson(HINSTANCE hInst) noexcept
        {
            HRSRC resInfo = FindResourceW(hInst, MAKEINTRESOURCEW(IDR_I18N_EN_US), RT_RCDATA);
            if (resInfo == nullptr)
            {
                return {};
            }
            const DWORD byteSize = SizeofResource(hInst, resInfo);
            HGLOBAL resData = LoadResource(hInst, resInfo);
            if (byteSize == 0 || resData == nullptr)
            {
                return {};
            }
            const void* locked = LockResource(resData);
            if (locked == nullptr)
            {
                return {};
            }
            return std::string_view(static_cast<const char*>(locked), byteSize);
        }
        constexpr UINT WM_APP_SETTINGS_FILE_CHANGED = WM_APP + 101;
        constexpr UINT_PTR kSettingsReloadTimerId = 1;
        constexpr UINT kDebounceReloadMs = 150;
        constexpr int64_t kSelfWriteSuppressionMs = 500;
        constexpr int64_t kUiStateDebounceMs = 300;
        constexpr int64_t kHoverTickMinGapMs = 60;
        constexpr int64_t kCaptureBlinkDurationMs = 10000;

        constexpr float kBaseWindowWidth = 1140.0f;
        constexpr float kBaseWindowHeight = 740.0f;
        constexpr float kMinWindowWidth = 860.0f;
        constexpr float kMinWindowHeight = 560.0f;
        constexpr float kMinLeftPanelWidth = 320.0f;
        constexpr float kMaxLeftPanelWidth = 520.0f;

        std::atomic<int64_t> g_lastSelfWriteMs{ 0 };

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

        std::string BuildDefaultSettingsJson(const std::array<ModuleSlotInfo, kGridSlotCount>& slots)
        {
            std::string json;
            for (const auto& slot : slots)
            {
                if (slot.occupied)
                {
                    json = ToggleModuleInJson(json, slot.settingsKey, slot.defaultEnabled);
                }
            }
            return json;
        }

        bool QuerySystemAnimationsEnabled() noexcept
        {
            BOOL enabled = TRUE;
            if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) != FALSE)
            {
                return enabled != FALSE;
            }
            return true;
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
            const int clampedW = std::min(width, std::max(400, workW));
            const int clampedH = std::min(height, std::max(300, workH));
            const int left = monitorInfo.rcWork.left + std::max(0, (workW - clampedW) / 2);
            const int top = monitorInfo.rcWork.top + std::max(0, (workH - clampedH) / 2);

            return RECT{ left, top, left + clampedW, top + clampedH };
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

        void UpdateRowDisplayFields(ShortcutRowState& rowState, const ShortcutRowDescriptor& desc)
        {
            if (desc.kind == ShortcutRowKind::Chord)
            {
                rowState.chips = ToChips(rowState.chord);
                rowState.displayChordUtf8 = ToDisplayString(rowState.chord);
            }
        }

        void PollHotkeyCapture(AppState& state)
        {
            state.hotkeyCapture.Tick();
            const CaptureOutcome outcome = state.hotkeyCapture.ConsumeOutcome();
            if (outcome.result == CaptureResult::None)
            {
                return;
            }

            switch (outcome.result)
            {
            case CaptureResult::Committed:
                CommitChordEdit(state, outcome.rowIndex, outcome.chord);
                break;
            case CaptureResult::Cleared:
                if (CommitChordEdit(state, outcome.rowIndex, HotkeyChord{}))
                {
                    ShowToast(state, state.Tr("toast.cleared"));
                }
                break;
            case CaptureResult::Canceled:
                PlayUiSound(state, PowerToys::Sound::SoundId::UiCancel);
                break;
            default:
                break;
            }
            state.RequestFrames();
        }

        bool CommitModuleJsonUpdate(
            AppState& state,
            size_t rowIndex,
            const std::wstring& moduleKey,
            const std::string& updatedJson,
            const char* successToast,
            bool playSavedSound)
        {
            const std::wstring moduleSettingsPath = PTSettingsHelper::get_module_save_file_location(moduleKey);
            if (!WriteFileUtf8Atomic(moduleSettingsPath, updatedJson))
            {
                if (rowIndex < state.shortcutRowStates.size())
                {
                    state.shortcutRowStates[rowIndex].writeError = true;
                }
                Logger::error(L"Failed to write module settings file {}", moduleSettingsPath);
                ShowToast(state, state.Tr("toast.write_failed"), true);
                PlayUiSound(state, PowerToys::Sound::SoundId::UiError);
                return false;
            }

            state.moduleJsonCache[moduleKey] = updatedJson;
            if (rowIndex < state.shortcutRowStates.size())
            {
                state.shortcutRowStates[rowIndex].writeError = false;
            }

            const std::string ipcJson = BuildRunnerPowertoysIpcJson(moduleKey, updatedJson);
            RunnerLink::SendCopyDataJson(state.hwnd, ipcJson);

            if (successToast != nullptr && *successToast != '\0')
            {
                ShowToast(state, successToast);
            }
            if (playSavedSound)
            {
                PlayUiSound(state, PowerToys::Sound::SoundId::UiCaptureSaved);
            }
            state.RequestFrames();
            return true;
        }

        void RenderFrameUi(AppState& state)
        {
            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            const auto& p = Theme::GetOverseerPalette();
            const float scale = state.GetDpiScale();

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

            if (ImGui::Begin("##TailoredPowerToysSettingsRoot", nullptr, kRootFlags))
            {
                Views::RenderMenuBar(state);

                const float splitterW = std::floor(6.0f * scale);
                const ImVec2 contentAvail = ImGui::GetContentRegionAvail();
                const float minLeftPx = kMinLeftPanelWidth * scale;
                const float maxLeftPx = std::min(kMaxLeftPanelWidth * scale, std::max(minLeftPx, contentAvail.x - 360.0f * scale));
                const float leftPx = std::clamp(std::floor(state.uiState.leftPanelWidth * scale), minLeftPx, maxLeftPx);

                Views::RenderShortcutLedger(state, leftPx);

                ImGui::SameLine(0.0f, 0.0f);

                // Draggable vertical splitter between Shortcut Ledger and Status Grid.
                const ImVec2 splitMin = ImGui::GetCursorScreenPos();
                ImGui::InvisibleButton("##LedgerSplitter", ImVec2(splitterW, std::max(1.0f, contentAvail.y)));
                const bool splitHovered = ImGui::IsItemHovered();
                const bool splitActive = ImGui::IsItemActive();
                if (splitHovered || splitActive)
                {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                }
                if (splitActive && std::abs(ImGui::GetIO().MouseDelta.x) > 0.01f)
                {
                    const float newPx = std::clamp(leftPx + ImGui::GetIO().MouseDelta.x, minLeftPx, maxLeftPx);
                    state.uiState.leftPanelWidth = std::clamp(newPx / scale, kMinLeftPanelWidth, kMaxLeftPanelWidth);
                    ScheduleUiStateSave(state);
                    state.RequestFrames();
                }

                ImDrawList* rootDl = ImGui::GetWindowDrawList();
                const float lineX = std::floor(splitMin.x + splitterW * 0.5f);
                rootDl->AddLine(
                    ImVec2(lineX, splitMin.y),
                    ImVec2(lineX, splitMin.y + contentAvail.y),
                    Theme::ToU32((splitHovered || splitActive) ? p.fgPrimary : p.lineDim, (splitHovered || splitActive) ? 0.90f : 0.45f),
                    (splitHovered || splitActive) ? 2.0f * scale : 1.0f * scale);

                ImGui::SameLine(0.0f, 0.0f);

                Views::RenderStatusGrid(state);
                Views::RenderAboutModal(state);
                Views::RenderUpdateModal(state);
            }
            ImGui::End();
            ImGui::PopStyleVar(2);

            Views::RenderToastOverlay(state);
            Views::RenderBootSplashOverlay(state);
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
                case WM_APP_CAPTURE_CHANGED:
                case Updater::WM_APP_UPDATER_STATE_CHANGED:
                    state->RequestFrames();
                    break;
                case WM_ACTIVATE:
                    if (LOWORD(wParam) == WA_INACTIVE && state->hotkeyCapture.IsActive())
                    {
                        state->hotkeyCapture.Cancel();
                    }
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
                    state->animationsEnabled = QuerySystemAnimationsEnabled();
                    Theme::ApplyOverseerWindowChrome(hwnd);
                    state->RequestFrames();
                    break;
                case WM_APP_SETTINGS_FILE_CHANGED:
                    SetTimer(hwnd, kSettingsReloadTimerId, kDebounceReloadMs, nullptr);
                    state->RequestFrames(2);
                    return 0;
                case WM_TIMER:
                    if (wParam == kSettingsReloadTimerId)
                    {
                        KillTimer(hwnd, kSettingsReloadTimerId);
                        ReloadAllFromDisk(*state);
                        return 0;
                    }
                    break;
                case WM_CLOSE:
                    DestroyWindow(hwnd);
                    return 0;
                case WM_DESTROY:
                    KillTimer(hwnd, kSettingsReloadTimerId);
                    state->hotkeyCapture.Cancel();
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

        DWORD ComputeIdleWaitMs(const AppState& state, int64_t nowMs) noexcept
        {
            DWORD waitMs = state.occluded ? 100U : INFINITE;

            if (state.uiStateDirty)
            {
                const int64_t rem = std::max<int64_t>(10, kUiStateDebounceMs - (nowMs - state.uiStateDirtySinceMs));
                waitMs = std::min<DWORD>(waitMs, static_cast<DWORD>(rem));
            }
            if (!state.toastText.empty() && nowMs < state.toastExpireMs)
            {
                const int64_t rem = std::min<int64_t>(250, std::max<int64_t>(16, state.toastExpireMs - nowMs));
                waitMs = std::min<DWORD>(waitMs, static_cast<DWORD>(rem));
            }
            if (state.hotkeyCapture.IsActive())
            {
                const int64_t rem = (nowMs < state.captureCursorBlinkStopMs) ? 180 : 250;
                waitMs = std::min<DWORD>(waitMs, static_cast<DWORD>(rem));
            }
            return waitMs;
        }
    }

    int64_t SteadyNowMs() noexcept
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    void ShowToast(AppState& state, std::string text, bool isError, int64_t durationMs)
    {
        state.toastText = std::move(text);
        state.toastIsError = isError;
        state.toastExpireMs = SteadyNowMs() + durationMs;
        state.RequestFrames();
    }

    void PlayUiSound(AppState& state, PowerToys::Sound::SoundId id) noexcept
    {
        if (!state.uiState.sound || state.uiState.volume <= 0)
        {
            return;
        }
        state.soundPlayer.PlayPreset(id);
    }

    void PlayHoverTick(AppState& state) noexcept
    {
        if (!state.uiState.sound || state.uiState.volume <= 0)
        {
            return;
        }
        const int64_t nowMs = SteadyNowMs();
        if (nowMs - state.lastHoverTickMs < kHoverTickMinGapMs)
        {
            return;
        }
        state.lastHoverTickMs = nowMs;
        state.soundPlayer.PlayPreset(PowerToys::Sound::SoundId::UiHoverTick);
    }

    void ScheduleUiStateSave(AppState& state) noexcept
    {
        state.uiStateDirty = true;
        state.uiStateDirtySinceMs = SteadyNowMs();
    }

    void FlushUiStateSave(AppState& state, bool force)
    {
        if (!state.uiStateDirty)
        {
            return;
        }
        const int64_t nowMs = SteadyNowMs();
        if (!force && (nowMs - state.uiStateDirtySinceMs) < kUiStateDebounceMs)
        {
            return;
        }

        const std::string json = SerializeUiStateJson(state.uiState);
        if (!WriteFileUtf8Atomic(state.uiStatePath, json))
        {
            Logger::warn(L"Failed to persist UI state to {}", state.uiStatePath);
        }
        state.uiStateDirty = false;
    }

    void RebuildSlotsFromUiState(AppState& state)
    {
        // Preserve current enabled states across grid reorders.
        std::unordered_map<std::wstring, bool> prevEnabled;
        for (const auto& s : state.slots)
        {
            if (s.occupied)
            {
                prevEnabled[s.settingsKey] = s.enabled;
            }
        }

        NormalizeGrid(state.uiState.grid);
        state.slots = BuildGridSlotsFromOrder(state.uiState.grid);
        RefreshBuiltStatus(state.slots, state.exeDirectory);

        for (size_t i = 0; i < state.slots.size(); ++i)
        {
            auto& slot = state.slots[i];
            if (!slot.occupied)
            {
                state.displayNamesUtf8[i].clear();
                state.descriptionsUtf8[i].clear();
                continue;
            }
            if (const auto it = prevEnabled.find(slot.settingsKey); it != prevEnabled.end())
            {
                slot.enabled = it->second;
            }
            state.displayNamesUtf8[i] = LocalizedModuleName(state, slot.settingsKey);
            const ModuleDescriptor* desc = FindModuleDescriptor(slot.settingsKey);
            state.descriptionsUtf8[i] = desc ? LocalizedModuleDesc(state, slot.settingsKey) : std::string{};
        }

        RebuildShortcutSummaries(state);
    }

    const char* LocalizedModuleName(const AppState& state, std::wstring_view settingsKey, const char* fallbackUtf8)
    {
        const std::string key = "module." + WideToUtf8(settingsKey) + ".name";
        if (fallbackUtf8 != nullptr)
        {
            return state.i18n.Get(key, fallbackUtf8);
        }
        const char* val = state.i18n.Get(key, nullptr);
        if (val != nullptr && std::string_view(val) != key)
        {
            return val;
        }
        const ModuleDescriptor* mod = FindModuleDescriptor(settingsKey);
        thread_local std::string fallbackBuf;
        fallbackBuf = mod ? WideToUtf8(mod->displayName) : WideToUtf8(settingsKey);
        return fallbackBuf.c_str();
    }

    const char* LocalizedModuleDesc(const AppState& state, std::wstring_view settingsKey, const char* fallbackUtf8)
    {
        const std::string key = "module." + WideToUtf8(settingsKey) + ".desc";
        if (fallbackUtf8 != nullptr)
        {
            return state.i18n.Get(key, fallbackUtf8);
        }
        const char* val = state.i18n.Get(key, nullptr);
        if (val != nullptr && std::string_view(val) != key)
        {
            return val;
        }
        const ModuleDescriptor* mod = FindModuleDescriptor(settingsKey);
        thread_local std::string fallbackBuf;
        fallbackBuf = mod ? WideToUtf8(mod->description) : std::string{};
        return fallbackBuf.c_str();
    }

    const char* LocalizedShortcutLabel(const AppState& state, const ShortcutRowDescriptor& desc)
    {
        const std::string key = "shortcut." + WideToUtf8(desc.moduleKey) + "." + WideToUtf8(desc.propertyKey);
        const char* val = state.i18n.Get(key, nullptr);
        if (val != nullptr && std::string_view(val) != key)
        {
            return val;
        }
        thread_local std::string fallbackBuf;
        fallbackBuf = WideToUtf8(desc.actionLabel);
        return fallbackBuf.c_str();
    }

    const char* LocalizedEnumOption(const AppState& state, const ShortcutRowDescriptor& desc, int value)
    {
        const std::string key = "enum." + WideToUtf8(desc.moduleKey) + "." + WideToUtf8(desc.propertyKey) + "." + std::to_string(value);
        const char* val = state.i18n.Get(key, nullptr);
        if (val != nullptr && std::string_view(val) != key)
        {
            return val;
        }
        for (const auto& opt : desc.enumOptions)
        {
            if (opt.value == value)
            {
                thread_local std::string fallbackBuf;
                fallbackBuf = WideToUtf8(opt.label);
                return fallbackBuf.c_str();
            }
        }
        return "—";
    }

    void ApplyLanguagePreference(AppState& state, std::string_view preferredLangTag, bool persist)
    {
        state.preferredLanguage.assign(preferredLangTag);
        if (persist)
        {
            if (!WriteLanguagePreference(state.rootSettingsFolder, preferredLangTag))
            {
                ShowToast(state, state.Tr("toast.write_failed"), true);
                PlayUiSound(state, PowerToys::Sound::SoundId::UiError);
                return;
            }
        }

        const std::string effectiveLocale = ResolveCurrentUserLocale(state.preferredLanguage);
        const std::filesystem::path i18nDir = std::filesystem::path(state.exeDirectory) / L"Assets" / L"SettingsUI" / L"i18n";
        state.i18n.LoadFromDirectory(i18nDir.wstring(), effectiveLocale, LoadEmbeddedEnglishJson(state.hInstance));

        RebuildSlotsFromUiState(state);
        if (state.hwnd != nullptr && IsWindow(state.hwnd))
        {
            const std::wstring title = Utf8ToWide(state.Tr("app.window_title"));
            if (!title.empty())
            {
                SetWindowTextW(state.hwnd, title.c_str());
            }
        }
        if (persist)
        {
            ShowToast(state, state.Tr("toast.language_updated"));
            PlayUiSound(state, PowerToys::Sound::SoundId::UiMenuOpen);
        }
        state.RequestFrames();
    }

    void RecomputeConflicts(AppState& state)
    {
        const auto rows = GetShortcutRows();
        std::vector<HotkeyBindingEntry> entries;
        entries.reserve(rows.size());

        for (size_t i = 0; i < rows.size() && i < state.shortcutRowStates.size(); ++i)
        {
            state.shortcutRowStates[i].internalConflictRows.clear();
            state.shortcutRowStates[i].systemConflict = false;

            if (rows[i].kind != ShortcutRowKind::Chord)
            {
                continue;
            }

            const ModuleDescriptor* mod = FindModuleDescriptor(rows[i].moduleKey);
            entries.push_back(HotkeyBindingEntry{
                .rowIndex = i,
                .moduleKey = std::wstring(rows[i].moduleKey),
                .moduleDisplayName = mod ? std::wstring(mod->displayName) : std::wstring(rows[i].moduleKey),
                .actionLabel = std::wstring(rows[i].actionLabel),
                .chord = state.shortcutRowStates[i].chord
            });

            state.shortcutRowStates[i].systemConflict = ProbeSystemHotkeyConflict(state.shortcutRowStates[i].chord);
        }

        const std::vector<HotkeyConflict> conflicts = FindInternalConflicts(entries);
        state.internalConflictCount = conflicts.size();
        for (const auto& c : conflicts)
        {
            if (c.rowIndex < state.shortcutRowStates.size())
            {
                state.shortcutRowStates[c.rowIndex].internalConflictRows = c.conflictingRowIndices;
            }
        }
    }

    void RebuildShortcutSummaries(AppState& state)
    {
        const auto rows = GetShortcutRows();
        for (size_t i = 0; i < state.slots.size(); ++i)
        {
            const auto& slot = state.slots[i];
            if (!slot.occupied)
            {
                state.shortcutSummariesUtf8[i].clear();
                continue;
            }

            const std::vector<size_t> indices = GetShortcutRowIndicesForModule(slot.settingsKey);
            if (indices.empty())
            {
                state.shortcutSummariesUtf8[i] = state.Tr("ledger.no_shortcuts");
                continue;
            }

            std::string summary;
            int shown = 0;
            for (const size_t rIdx : indices)
            {
                if (rIdx >= rows.size() || rIdx >= state.shortcutRowStates.size())
                {
                    continue;
                }
                if (rows[rIdx].kind != ShortcutRowKind::Chord)
                {
                    continue;
                }
                if (IsUnassigned(state.shortcutRowStates[rIdx].chord))
                {
                    continue;
                }
                if (!summary.empty())
                {
                    summary += ", ";
                }
                summary += state.shortcutRowStates[rIdx].displayChordUtf8;
                ++shown;
                if (shown >= 2)
                {
                    if (indices.size() > 2)
                    {
                        summary += " ...";
                    }
                    break;
                }
            }

            if (summary.empty())
            {
                summary = (rows[indices.front()].kind == ShortcutRowKind::Chord)
                    ? state.Tr("ledger.summary_unassigned")
                    : state.Tr("ledger.summary_configurable");
            }
            state.shortcutSummariesUtf8[i] = std::move(summary);
        }
    }

    void ReloadAllFromDisk(AppState& state)
    {
        std::string generalJson;
        if (!ReadFileUtf8(state.settingsPath, generalJson))
        {
            generalJson.clear();
        }
        ApplyEnabledStatesFromJson(state.slots, generalJson);
        RefreshBuiltStatus(state.slots, state.exeDirectory);

        state.moduleJsonCache.clear();
        for (const auto& mod : GetModuleCatalog())
        {
            std::string modJson;
            const std::wstring modPath = PTSettingsHelper::get_module_save_file_location(mod.settingsKey);
            ReadFileUtf8(modPath, modJson);
            state.moduleJsonCache[std::wstring(mod.settingsKey)] = std::move(modJson);
        }

        const auto rows = GetShortcutRows();
        state.shortcutRowStates.resize(rows.size());
        for (size_t i = 0; i < rows.size(); ++i)
        {
            const auto& desc = rows[i];
            auto& rs = state.shortcutRowStates[i];
            const auto it = state.moduleJsonCache.find(std::wstring(desc.moduleKey));
            const std::string_view jsonView = (it != state.moduleJsonCache.end()) ? std::string_view(it->second) : std::string_view{};

            switch (desc.kind)
            {
            case ShortcutRowKind::Chord:
                rs.chord = ReadModuleHotkey(jsonView, desc);
                UpdateRowDisplayFields(rs, desc);
                break;
            case ShortcutRowKind::Enum:
                rs.intValue = ReadModuleIntProp(jsonView, desc);
                break;
            case ShortcutRowKind::Bool:
                rs.boolValue = ReadModuleBoolProp(jsonView, desc);
                break;
            default:
                break;
            }
        }

        RecomputeConflicts(state);
        RebuildShortcutSummaries(state);
        state.RequestFrames();
    }

    const ModuleSlotInfo* FindSlotByModuleKey(const AppState& state, std::wstring_view moduleKey) noexcept
    {
        for (const auto& slot : state.slots)
        {
            if (slot.occupied && slot.settingsKey == moduleKey)
            {
                return &slot;
            }
        }
        return nullptr;
    }

    bool IsModuleInstalled(const AppState& state, std::wstring_view moduleKey) noexcept
    {
        const ModuleSlotInfo* slot = FindSlotByModuleKey(state, moduleKey);
        return slot != nullptr && slot->built;
    }

    bool IsModuleEnabled(const AppState& state, std::wstring_view moduleKey) noexcept
    {
        const ModuleSlotInfo* slot = FindSlotByModuleKey(state, moduleKey);
        return slot != nullptr && slot->enabled;
    }

    void OpenSettingsJsonInEditor(AppState& state)
    {
        std::error_code ec;
        if (!std::filesystem::exists(state.settingsPath, ec))
        {
            const std::string defaultJson = BuildDefaultSettingsJson(state.slots);
            g_lastSelfWriteMs.store(SteadyNowMs());
            if (WriteFileUtf8Atomic(state.settingsPath, defaultJson))
            {
                g_lastSelfWriteMs.store(SteadyNowMs());
            }
            else
            {
                Logger::error(L"Failed to create default settings.json at {}", state.settingsPath);
                ShowToast(state, state.Tr("toast.write_failed"), true);
                PlayUiSound(state, PowerToys::Sound::SoundId::UiError);
                return;
            }
        }

        const HINSTANCE result = ShellExecuteW(state.hwnd, L"open", state.settingsPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32)
        {
            Logger::warn(L"ShellExecuteW failed to open {} (code {})", state.settingsPath, reinterpret_cast<INT_PTR>(result));
        }
    }

    void OpenSettingsFolder(AppState& state)
    {
        std::error_code ec;
        std::filesystem::create_directories(state.rootSettingsFolder, ec);
        const HINSTANCE result = ShellExecuteW(state.hwnd, L"explore", state.rootSettingsFolder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32)
        {
            Logger::warn(L"ShellExecuteW failed to open folder {}", state.rootSettingsFolder);
        }
    }

    void OpenModuleSettingsJson(AppState& state, const std::wstring& moduleKey)
    {
        const std::wstring modPath = PTSettingsHelper::get_module_save_file_location(moduleKey);
        std::error_code ec;
        if (!std::filesystem::exists(modPath, ec))
        {
            JsonValue skeleton = JsonValue::MakeObject();
            skeleton.SetObjectField("name", JsonValue::MakeString(WideToUtf8(moduleKey)));
            skeleton.SetObjectField("version", JsonValue::MakeString("1.0"));
            skeleton.SetObjectField("properties", JsonValue::MakeObject());
            if (!WriteFileUtf8Atomic(modPath, SerializeJsonDocument(skeleton)))
            {
                ShowToast(state, state.Tr("toast.write_failed"), true);
                PlayUiSound(state, PowerToys::Sound::SoundId::UiError);
                return;
            }
        }

        const HINSTANCE result = ShellExecuteW(state.hwnd, L"open", modPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32)
        {
            Logger::warn(L"ShellExecuteW failed to open {}", modPath);
        }
    }

    bool DoesModuleLogFolderExist(const std::wstring& moduleKey)
    {
        const std::filesystem::path logDir =
            std::filesystem::path(PTSettingsHelper::get_module_save_folder_location(moduleKey)) / LogSettings::logPath;
        std::error_code ec;
        return std::filesystem::is_directory(logDir, ec) && !ec;
    }

    void OpenModuleLogFolder(AppState& state, const std::wstring& moduleKey)
    {
        const std::filesystem::path logDir =
            std::filesystem::path(PTSettingsHelper::get_module_save_folder_location(moduleKey)) / LogSettings::logPath;
        std::error_code ec;
        if (!std::filesystem::is_directory(logDir, ec))
        {
            return;
        }
        ShellExecuteW(state.hwnd, L"explore", logDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    void ResetGridLayout(AppState& state)
    {
        state.uiState.grid = BuildDefaultGridOrder();
        RebuildSlotsFromUiState(state);
        ScheduleUiStateSave(state);
        PlayUiSound(state, PowerToys::Sound::SoundId::UiDropSwap);
        ShowToast(state, state.Tr("toast.grid_reset"));
        state.RequestFrames();
    }

    void SwapSlotsAndPersist(AppState& state, int slotA, int slotB)
    {
        if (!SwapGridSlots(state.uiState.grid, slotA, slotB))
        {
            return;
        }
        RebuildSlotsFromUiState(state);
        ScheduleUiStateSave(state);
        PlayUiSound(state, PowerToys::Sound::SoundId::UiDropSwap);
        state.RequestFrames();
    }

    void ResetModuleSlotToDefault(AppState& state, const std::wstring& moduleKey)
    {
        if (!ResetSlotToDefault(state.uiState.grid, moduleKey))
        {
            return;
        }
        RebuildSlotsFromUiState(state);
        ScheduleUiStateSave(state);
        PlayUiSound(state, PowerToys::Sound::SoundId::UiDropSwap);
        state.RequestFrames();
    }

    void ClosePowerToysAndSettings(AppState& state) noexcept
    {
        RunnerLink::SendClosePowerToysCommand();
        PostMessageW(state.hwnd, WM_CLOSE, 0, 0);
    }

    bool ToggleModuleSlot(AppState& state, int slotIndex)
    {
        if (slotIndex < 0 || slotIndex >= kGridSlotCount)
        {
            return false;
        }

        ModuleSlotInfo& slot = state.slots[static_cast<size_t>(slotIndex)];
        if (!slot.occupied)
        {
            return false;
        }

        if (!slot.built)
        {
            ShowToast(state, state.Tr("toast.module_not_installed"), true);
            PlayUiSound(state, PowerToys::Sound::SoundId::UiError);
            return false;
        }

        const bool newValue = !slot.enabled;

        std::error_code ec;
        const bool fileExists = std::filesystem::exists(state.settingsPath, ec);
        std::string existingJson;
        if (fileExists && !ReadFileUtf8(state.settingsPath, existingJson))
        {
            state.slotWriteError[static_cast<size_t>(slotIndex)] = true;
            state.slotWriteErrorMsg[static_cast<size_t>(slotIndex)] = state.Tr("error.read_settings_failed");
            Logger::error(L"Failed to read existing settings.json before toggling {}", slot.settingsKey);
            ShowToast(state, state.Tr("toast.write_failed"), true);
            PlayUiSound(state, PowerToys::Sound::SoundId::UiError);
            return false;
        }

        const std::string updatedJson = ToggleModuleInJson(existingJson, slot.settingsKey, newValue);

        g_lastSelfWriteMs.store(SteadyNowMs());
        if (!WriteFileUtf8Atomic(state.settingsPath, updatedJson))
        {
            state.slotWriteError[static_cast<size_t>(slotIndex)] = true;
            state.slotWriteErrorMsg[static_cast<size_t>(slotIndex)] = state.Tr("error.write_settings_failed");
            Logger::error(L"Failed to write settings.json while toggling {}", slot.settingsKey);
            ShowToast(state, state.Tr("toast.write_failed"), true);
            PlayUiSound(state, PowerToys::Sound::SoundId::UiError);
            return false;
        }
        g_lastSelfWriteMs.store(SteadyNowMs());

        state.slotWriteError[static_cast<size_t>(slotIndex)] = false;
        state.slotWriteErrorMsg[static_cast<size_t>(slotIndex)].clear();
        slot.enabled = newValue;

        RunnerLink::SendReloadSettingsCommand();
        PlayUiSound(state, newValue ? PowerToys::Sound::SoundId::UiTileOn : PowerToys::Sound::SoundId::UiTileOff);
        state.RequestFrames();
        return true;
    }

    bool CommitChordEdit(AppState& state, size_t rowIndex, const HotkeyChord& newChord)
    {
        const auto rows = GetShortcutRows();
        if (rowIndex >= rows.size() || rowIndex >= state.shortcutRowStates.size())
        {
            return false;
        }

        const ShortcutRowDescriptor& desc = rows[rowIndex];
        const std::wstring moduleKey(desc.moduleKey);
        const std::wstring modPath = PTSettingsHelper::get_module_save_file_location(moduleKey);

        std::string latestJson;
        ReadFileUtf8(modPath, latestJson);
        const std::string updatedJson = WriteModuleHotkeyInJson(latestJson, moduleKey, desc, newChord);

        if (!CommitModuleJsonUpdate(state, rowIndex, moduleKey, updatedJson, IsUnassigned(newChord) ? state.Tr("toast.cleared") : state.Tr("toast.saved"), true))
        {
            return false;
        }

        state.shortcutRowStates[rowIndex].chord = newChord;
        UpdateRowDisplayFields(state.shortcutRowStates[rowIndex], desc);
        RecomputeConflicts(state);
        RebuildShortcutSummaries(state);
        return true;
    }

    bool CommitEnumEdit(AppState& state, size_t rowIndex, int newValue)
    {
        const auto rows = GetShortcutRows();
        if (rowIndex >= rows.size() || rowIndex >= state.shortcutRowStates.size())
        {
            return false;
        }

        const ShortcutRowDescriptor& desc = rows[rowIndex];
        const std::wstring moduleKey(desc.moduleKey);
        const std::wstring modPath = PTSettingsHelper::get_module_save_file_location(moduleKey);

        std::string latestJson;
        ReadFileUtf8(modPath, latestJson);
        const std::string updatedJson = WriteModuleIntPropInJson(latestJson, moduleKey, desc, newValue);

        if (!CommitModuleJsonUpdate(state, rowIndex, moduleKey, updatedJson, state.Tr("toast.saved"), true))
        {
            return false;
        }

        state.shortcutRowStates[rowIndex].intValue = newValue;
        return true;
    }

    bool CommitBoolEdit(AppState& state, size_t rowIndex, bool newValue)
    {
        const auto rows = GetShortcutRows();
        if (rowIndex >= rows.size() || rowIndex >= state.shortcutRowStates.size())
        {
            return false;
        }

        const ShortcutRowDescriptor& desc = rows[rowIndex];
        const std::wstring moduleKey(desc.moduleKey);
        const std::wstring modPath = PTSettingsHelper::get_module_save_file_location(moduleKey);

        std::string latestJson;
        ReadFileUtf8(modPath, latestJson);
        const std::string updatedJson = WriteModuleBoolPropInJson(latestJson, moduleKey, desc, newValue);

        if (!CommitModuleJsonUpdate(state, rowIndex, moduleKey, updatedJson, state.Tr("toast.saved"), true))
        {
            return false;
        }

        state.shortcutRowStates[rowIndex].boolValue = newValue;
        return true;
    }

    void StartHotkeyCapture(AppState& state, size_t rowIndex)
    {
        if (state.hotkeyCapture.Begin(state.hwnd, rowIndex))
        {
            state.captureCursorBlinkStopMs = SteadyNowMs() + kCaptureBlinkDurationMs;
            PlayUiSound(state, PowerToys::Sound::SoundId::UiCaptureStart);
            state.RequestFrames();
        }
        else
        {
            ShowToast(state, state.Tr("toast.capture_failed"), true);
            PlayUiSound(state, PowerToys::Sound::SoundId::UiError);
        }
    }

    int Run(HINSTANCE hInstance, int nCmdShow)
    {
        AppState state{};
        state.hInstance = hInstance;
        state.rootSettingsFolder = PTSettingsHelper::get_root_save_folder_location();
        state.settingsPath = PTSettingsHelper::get_powertoys_general_save_file_location();
        state.uiStatePath = (std::filesystem::path(state.rootSettingsFolder) / L"SettingsUI" / L"ui_state.json").wstring();
        state.exeDirectory = get_module_folderpath();
        state.productVersionUtf8 = WideToUtf8(get_product_version());
        state.animationsEnabled = QuerySystemAnimationsEnabled();
        DPIAware::GetScreenDPIForCursor(state.dpi);

        // Load localization using original PowerToys language.json configuration.
        state.preferredLanguage = ReadLanguagePreference(state.rootSettingsFolder);
        const std::string effectiveLocale = ResolveCurrentUserLocale(state.preferredLanguage);
        const std::filesystem::path i18nDir = std::filesystem::path(state.exeDirectory) / L"Assets" / L"SettingsUI" / L"i18n";
        state.i18n.LoadFromDirectory(i18nDir.wstring(), effectiveLocale, LoadEmbeddedEnglishJson(hInstance));

        // Load persisted UI state (grid order, boot splash, sound, volume, splitter width).
        std::string uiStateJson;
        ReadFileUtf8(state.uiStatePath, uiStateJson);
        state.uiState = ParseUiStateJson(uiStateJson);
        RebuildSlotsFromUiState(state);
        ReloadAllFromDisk(state);

        // Initialize shared XAudio2 procedural sound engine.
        state.soundPlayer.Initialize();
        state.soundPlayer.SetMuted(!state.uiState.sound);
        state.soundPlayer.SetVolume(static_cast<float>(state.uiState.volume) / 100.0f);

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_CLASSDC;
        wc.lpfnWndProc = SettingsWndProc;
        wc.hInstance = hInstance;
        wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_SETTINGS_APP));
        wc.hIconSm = static_cast<HICON>(LoadImageW(
            hInstance,
            MAKEINTRESOURCEW(IDI_SETTINGS_APP),
            IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON),
            GetSystemMetrics(SM_CYSMICON),
            LR_DEFAULTCOLOR));
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kSettingsWindowClassName;
        if (RegisterClassExW(&wc) == 0)
        {
            Logger::error(L"Failed to register Settings window class: {}", GetLastError());
            state.soundPlayer.Shutdown();
            return 1;
        }

        const std::wstring windowTitle = Utf8ToWide(state.Tr("app.window_title"));
        const RECT initialRect = ComputeInitialWindowRect(state.dpi);
        HWND hwnd = CreateWindowExW(
            0,
            kSettingsWindowClassName,
            windowTitle.empty() ? kWindowTitle : windowTitle.c_str(),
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
            UnregisterClassW(kSettingsWindowClassName, hInstance);
            state.soundPlayer.Shutdown();
            return 1;
        }

        DPIAware::GetScreenDPIForWindow(hwnd, state.dpi);
        Theme::ApplyOverseerWindowChrome(hwnd);

        if (!CreateDeviceD3D(state))
        {
            CleanupDeviceD3D(state);
            DestroyWindow(hwnd);
            UnregisterClassW(kSettingsWindowClassName, hInstance);
            state.soundPlayer.Shutdown();
            return 1;
        }

        // Load Smooth Stencil WIC icon atlas texture.
        state.iconAtlas.Initialize(hInstance, state.d3dDevice.get());

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

        state.fonts.LoadEmbeddedFonts(hInstance);
        Theme::ApplyOverseerStyle(state.GetDpiScale());
        state.pendingStyleUpdate = false;

        ImGui_ImplWin32_Init(hwnd);
        ImGui_ImplDX11_Init(state.d3dDevice.get(), state.d3dContext.get());

        const int initialShowCmd = (nCmdShow == SW_HIDE) ? SW_SHOWNORMAL : nCmdShow;
        ShowWindow(hwnd, initialShowCmd);
        UpdateWindow(hwnd);

        if (state.uiState.bootSplash && state.animationsEnabled)
        {
            state.bootSplashActive = true;
            state.bootSplashStartMs = SteadyNowMs();
            PlayUiSound(state, PowerToys::Sound::SoundId::UiBootSplash);
        }

        // Watch settings.json with 500 ms self-write suppression and 150 ms debounced reload.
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

            PollHotkeyCapture(state);
            FlushUiStateSave(state, false);

            const int64_t nowMs = SteadyNowMs();
            if (!state.toastText.empty() && nowMs >= state.toastExpireMs)
            {
                state.toastText.clear();
                state.RequestFrames(2);
            }

            const bool captureBlinkActive = state.hotkeyCapture.IsActive() && nowMs < state.captureCursorBlinkStopMs;
            const bool needContinuousFrames = state.bootSplashActive || state.activeFrames > 0;

            if (state.minimized || state.occluded || !needContinuousFrames)
            {
                const DWORD waitMs = state.minimized
                    ? (state.uiStateDirty ? static_cast<DWORD>(kUiStateDebounceMs) : INFINITE)
                    : ComputeIdleWaitMs(state, nowMs);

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
                if (!state.minimized && !state.occluded && (captureBlinkActive || !state.toastText.empty()))
                {
                    state.RequestFrames(1);
                }
                if (state.minimized || state.occluded || (!state.bootSplashActive && state.activeFrames <= 0))
                {
                    continue;
                }
            }

            if (state.pendingStyleUpdate)
            {
                Theme::ApplyOverseerStyle(state.GetDpiScale());
                state.pendingStyleUpdate = false;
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

            RenderFrameUi(state);

            ImGui::Render();

            const ImVec4& bg = Theme::GetOverseerPalette().bgVoid;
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

        // Clean shutdown order (release IconAtlas & COM objects before CoUninitialize in wWinMain).
        settingsWatcher.reset();
        if (stopEvent)
        {
            SetEvent(stopEvent.get());
        }
        if (lifecycleThread.joinable())
        {
            lifecycleThread.join();
        }

        state.updater.CancelAndJoin();
        state.hotkeyCapture.Cancel();
        FlushUiStateSave(state, true);
        state.soundPlayer.Shutdown();

        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();

        state.iconAtlas.Shutdown();
        CleanupDeviceD3D(state);

        if (IsWindow(hwnd))
        {
            DestroyWindow(hwnd);
        }
        UnregisterClassW(kSettingsWindowClassName, hInstance);

        return 0;
    }
}
