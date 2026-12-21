#include "pch.h"

#include "PairingDialog.h"

#include "App.h"
#include "Constants.h"
#include "resource.h"

#include <common/logger/logger.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace mwbrt
{
    namespace
    {
        constexpr float kBaseFontSize = 15.0f;
        constexpr int kLogicalWidth = 620;
        constexpr int kLogicalHeight = 560;
        constexpr size_t kTextBuffer = 256;

        struct DialogState
        {
            HWND hwnd = nullptr;
            wil::com_ptr_nothrow<ID3D11Device> device;
            wil::com_ptr_nothrow<ID3D11DeviceContext> context;
            wil::com_ptr_nothrow<IDXGISwapChain> swapChain;
            wil::com_ptr_nothrow<ID3D11RenderTargetView> rtv;
            UINT pendingWidth = 0;
            UINT pendingHeight = 0;
            bool minimized = false;
            float dpiScale = 1.0f;
            bool rescale = false;

            // UI state.
            PairingInfo info;
            uint64_t infoRefreshedMs = 0;
            bool showKey = false;
            std::array<char, kTextBuffer> remoteName{};
            std::array<char, kTextBuffer> remoteKey{};
            std::array<char, kTextBuffer> editSlotBuf{};
            std::string errorMessage;
        };

        std::string ToUtf8(std::wstring_view s)
        {
            return mwb::WideToUtf8(s);
        }

        std::wstring FromUtf8(const char* s)
        {
            return mwb::Utf8ToWide(s).value_or(L"");
        }

        template<size_t N>
        void SetBuffer(std::array<char, N>& buf, std::string_view s)
        {
            buf.fill('\0');
            const size_t n = std::min(s.size(), N - 1);
            std::copy_n(s.data(), n, buf.data());
        }

        void CreateRenderTarget(DialogState& st)
        {
            st.rtv.reset();
            wil::com_ptr_nothrow<ID3D11Texture2D> back;
            if (SUCCEEDED(st.swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), back.put_void())))
            {
                st.device->CreateRenderTargetView(back.get(), nullptr, st.rtv.put());
            }
        }

        bool CreateDevice(DialogState& st)
        {
            DXGI_SWAP_CHAIN_DESC sd{};
            sd.BufferCount = 2;
            sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            sd.BufferDesc.RefreshRate.Numerator = 60;
            sd.BufferDesc.RefreshRate.Denominator = 1;
            sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            sd.OutputWindow = st.hwnd;
            sd.SampleDesc.Count = 1;
            sd.Windowed = TRUE;
            sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
            D3D_FEATURE_LEVEL created = D3D_FEATURE_LEVEL_11_0;
            HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &sd, st.swapChain.put(), st.device.put(), &created, st.context.put());
            if (FAILED(hr))
            {
                hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &sd, st.swapChain.put(), st.device.put(), &created, st.context.put());
            }
            if (FAILED(hr))
            {
                Logger::error("MWB: pairing dialog D3D11 init failed: 0x{:08X}", static_cast<unsigned>(hr));
                return false;
            }
            CreateRenderTarget(st);
            return st.rtv != nullptr;
        }

        void ApplyStyle(DialogState& st)
        {
            ImGuiStyle style;
            ImGui::StyleColorsDark(&style);
            style.WindowRounding = 0.0f;
            style.FrameRounding = 5.0f;
            style.GrabRounding = 6.0f;
            style.PopupRounding = 6.0f;
            style.WindowPadding = ImVec2(14.0f, 14.0f);
            style.FramePadding = ImVec2(8.0f, 4.0f);
            style.ItemSpacing = ImVec2(8.0f, 7.0f);
            style.ScaleAllSizes(st.dpiScale);
            style.FontScaleDpi = st.dpiScale;
            ImGui::GetStyle() = style;
            st.rescale = false;
        }

        LRESULT CALLBACK DialogWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            if (msg == WM_NCCREATE)
            {
                const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            }
            auto* st = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (ImGui::GetCurrentContext() != nullptr && ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam))
            {
                return 1;
            }
            switch (msg)
            {
            case WM_SIZE:
                if (st != nullptr)
                {
                    st->minimized = wParam == SIZE_MINIMIZED;
                    if (!st->minimized)
                    {
                        st->pendingWidth = LOWORD(lParam);
                        st->pendingHeight = HIWORD(lParam);
                    }
                }
                return 0;
            case WM_DPICHANGED:
                if (st != nullptr)
                {
                    st->dpiScale = static_cast<float>(HIWORD(wParam)) / 96.0f;
                    st->rescale = true;
                    const auto* r = reinterpret_cast<const RECT*>(lParam);
                    SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
                }
                return 0;
            case WM_SYSCOMMAND:
                if ((wParam & 0xFFF0) == SC_KEYMENU)
                {
                    return 0;
                }
                break;
            case WM_CLOSE:
                DestroyWindow(hwnd);
                return 0;
            case WM_DESTROY:
                PostQuitMessage(0);
                return 0;
            default:
                break;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        struct TileColors
        {
            ImU32 fill;
            ImU32 fillHovered;
            ImU32 border;
            ImU32 accent;
            ImU32 text;
            bool solidIndicator;
        };

        TileColors ColorsForSlotState(SlotState state) noexcept
        {
            switch (state)
            {
            case SlotState::Local:
                return {
                    IM_COL32(30, 62, 102, 255),
                    IM_COL32(38, 76, 122, 255),
                    IM_COL32(78, 168, 246, 255),
                    IM_COL32(78, 168, 246, 255),
                    IM_COL32(236, 244, 255, 255),
                    true,
                };
            case SlotState::Connected:
                return {
                    IM_COL32(26, 74, 44, 255),
                    IM_COL32(34, 90, 54, 255),
                    IM_COL32(64, 210, 108, 255),
                    IM_COL32(64, 210, 108, 255),
                    IM_COL32(232, 252, 238, 255),
                    true,
                };
            case SlotState::Offline:
                return {
                    IM_COL32(78, 38, 34, 255),
                    IM_COL32(94, 46, 42, 255),
                    IM_COL32(224, 118, 86, 255),
                    IM_COL32(224, 118, 86, 255),
                    IM_COL32(246, 224, 216, 255),
                    false,
                };
            case SlotState::Empty:
            default:
                return {
                    IM_COL32(30, 32, 36, 255),
                    IM_COL32(42, 46, 52, 255),
                    IM_COL32(78, 82, 92, 255),
                    IM_COL32(78, 82, 92, 255),
                    IM_COL32(130, 136, 148, 255),
                    false,
                };
            }
        }

        const char* TooltipStatusForSlotState(SlotState state) noexcept
        {
            switch (state)
            {
            case SlotState::Local:
                return "This PC";
            case SlotState::Connected:
                return "Connected";
            case SlotState::Offline:
                return "Offline / connecting";
            case SlotState::Empty:
            default:
                return "Empty";
            }
        }

        void ApplyMatrixNow(App& app, DialogState& st)
        {
            app.RequestApplyMatrix(st.info.matrix);
            st.infoRefreshedMs = NowMs();
        }

        void AssignSlot(App& app, DialogState& st, size_t slotIdx, std::wstring name)
        {
            name = std::wstring(mwb::Trim(name));
            if (!name.empty())
            {
                for (size_t i = 0; i < mwb::MAX_MACHINE; ++i)
                {
                    if (i != slotIdx && mwb::EqualsIgnoreCase(st.info.matrix.slots.at(i), name))
                    {
                        st.info.matrix.slots.at(i).clear();
                        st.info.slotState.at(i) = SlotState::Empty;
                    }
                }
            }
            st.info.matrix.slots.at(slotIdx) = name;
            if (name.empty())
            {
                st.info.slotState.at(slotIdx) = SlotState::Empty;
            }
            else if (mwb::EqualsIgnoreCase(name, st.info.localName))
            {
                st.info.slotState.at(slotIdx) = SlotState::Local;
            }
            else
            {
                st.info.slotState.at(slotIdx) = SlotState::Offline;
            }
            ApplyMatrixNow(app, st);
        }

        void RenderMachineGrid(App& app, DialogState& st)
        {
            const float scale = st.dpiScale;
            const size_t cols = st.info.matrix.oneRow ? 4 : 2;
            const size_t rows = st.info.matrix.oneRow ? 1 : 2;
            const float gap = 8.0f * scale;
            const float availW = ImGui::GetContentRegionAvail().x;
            const float tileW = std::max(60.0f * scale, (availW - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols));
            const float tileH = (st.info.matrix.oneRow ? 78.0f : 68.0f) * scale;
            const float rounding = 6.0f * scale;
            ImDrawList* dl = ImGui::GetWindowDrawList();

            std::optional<std::pair<size_t, size_t>> pendingSwap;

            for (size_t r = 0; r < rows; ++r)
            {
                for (size_t c = 0; c < cols; ++c)
                {
                    const size_t idx = r * cols + c;
                    if (c > 0)
                    {
                        ImGui::SameLine(0.0f, gap);
                    }

                    ImGui::PushID(static_cast<int>(idx));
                    const ImVec2 tileMin = ImGui::GetCursorScreenPos();
                    const ImVec2 tileMax(tileMin.x + tileW, tileMin.y + tileH);

                    const bool clicked = ImGui::InvisibleButton("##tile", ImVec2(tileW, tileH));
                    const bool hovered = ImGui::IsItemHovered();

                    const SlotState state = st.info.slotState.at(idx);
                    const TileColors col = ColorsForSlotState(state);
                    const std::string nameUtf8 = ToUtf8(st.info.matrix.slots.at(idx));

                    // Drag source (any occupied slot can be dragged to another slot).
                    if (!nameUtf8.empty() && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
                    {
                        ImGui::SetDragDropPayload("MWB_SLOT", &idx, sizeof(idx));
                        ImGui::TextUnformatted(nameUtf8.c_str());
                        ImGui::EndDragDropSource();
                    }

                    bool isDropHover = false;
                    if (ImGui::BeginDragDropTarget())
                    {
                        isDropHover = ImGui::GetDragDropPayload() != nullptr &&
                                      ImGui::GetDragDropPayload()->IsDataType("MWB_SLOT");
                        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MWB_SLOT"))
                        {
                            if (payload->DataSize == sizeof(size_t))
                            {
                                const size_t srcIdx = *static_cast<const size_t*>(payload->Data);
                                if (srcIdx < mwb::MAX_MACHINE && srcIdx != idx)
                                {
                                    pendingSwap = std::make_pair(srcIdx, idx);
                                }
                            }
                        }
                        ImGui::EndDragDropTarget();
                    }

                    // Draw tile background, top state bar, border, slot badge, indicator dot, and machine name.
                    dl->AddRectFilled(tileMin, tileMax, hovered ? col.fillHovered : col.fill, rounding);
                    if (state != SlotState::Empty)
                    {
                        const float barH = 4.0f * scale;
                        dl->AddRectFilled(tileMin, ImVec2(tileMax.x, tileMin.y + barH), col.accent, rounding, ImDrawFlags_RoundCornersTop);
                    }

                    const ImU32 borderCol = isDropHover ? IM_COL32(255, 220, 90, 255) : col.border;
                    const float borderThick = (isDropHover ? 2.5f : (state == SlotState::Empty ? 1.0f : 1.75f)) * scale;
                    dl->AddRect(tileMin, tileMax, borderCol, rounding, 0, borderThick);

                    // Top-left slot number badge (1..4, matching Ctrl+Alt+F1..F4).
                    char badge[8]{};
                    std::snprintf(badge, sizeof(badge), "%zu", idx + 1);
                    dl->AddText(ImVec2(tileMin.x + 8.0f * scale, tileMin.y + 8.0f * scale), IM_COL32(190, 200, 214, 180), badge);

                    // Top-right connection state dot (solid = local/connected, hollow ring = offline).
                    if (state != SlotState::Empty)
                    {
                        const float dotR = 4.5f * scale;
                        const ImVec2 dotCenter(tileMax.x - 11.0f * scale, tileMin.y + 15.0f * scale);
                        if (col.solidIndicator)
                        {
                            dl->AddCircleFilled(dotCenter, dotR, col.accent);
                        }
                        else
                        {
                            dl->AddCircle(dotCenter, dotR, col.accent, 0, 1.75f * scale);
                        }
                    }

                    // Center content: machine name or "+" for empty slot.
                    const float padX = 8.0f * scale;
                    dl->PushClipRect(ImVec2(tileMin.x + padX, tileMin.y), ImVec2(tileMax.x - padX, tileMax.y), true);
                    if (nameUtf8.empty())
                    {
                        const ImVec2 center((tileMin.x + tileMax.x) * 0.5f, (tileMin.y + tileMax.y) * 0.5f + 2.0f * scale);
                        const float arm = 7.0f * scale;
                        dl->AddLine(ImVec2(center.x - arm, center.y), ImVec2(center.x + arm, center.y), col.text, 1.5f * scale);
                        dl->AddLine(ImVec2(center.x, center.y - arm), ImVec2(center.x, center.y + arm), col.text, 1.5f * scale);
                    }
                    else
                    {
                        const ImVec2 ts = ImGui::CalcTextSize(nameUtf8.c_str());
                        const float textX = ts.x <= (tileW - padX * 2.0f)
                                                ? (tileMin.x + (tileW - ts.x) * 0.5f)
                                                : (tileMin.x + padX);
                        const float textY = tileMin.y + (tileH - ts.y) * 0.5f + 4.0f * scale;
                        dl->AddText(ImVec2(std::floor(textX), std::floor(textY)), col.text, nameUtf8.c_str());
                    }
                    dl->PopClipRect();

                    if (hovered && ImGui::GetDragDropPayload() == nullptr)
                    {
                        if (nameUtf8.empty())
                        {
                            ImGui::SetTooltip("Slot %zu — Empty\nClick to assign, or drop a machine here", idx + 1);
                        }
                        else
                        {
                            ImGui::SetTooltip("Slot %zu: %s (%s)\nDrag to rearrange, click to edit", idx + 1, nameUtf8.c_str(), TooltipStatusForSlotState(state));
                        }
                    }

                    if (clicked)
                    {
                        SetBuffer(st.editSlotBuf, nameUtf8);
                        ImGui::OpenPopup("##slot_edit_popup");
                    }

                    if (ImGui::BeginPopup("##slot_edit_popup"))
                    {
                        ImGui::Text("Slot %zu", idx + 1);
                        ImGui::Separator();
                        if (!st.info.poolNames.empty())
                        {
                            for (const auto& poolName : st.info.poolNames)
                            {
                                const std::string pn = ToUtf8(poolName);
                                if (ImGui::Selectable(pn.c_str(), mwb::EqualsIgnoreCase(poolName, st.info.matrix.slots.at(idx))))
                                {
                                    AssignSlot(app, st, idx, poolName);
                                    ImGui::CloseCurrentPopup();
                                }
                            }
                            ImGui::Separator();
                        }
                        ImGui::SetNextItemWidth(180.0f * scale);
                        const bool enterPressed = ImGui::InputText("##edit_name", st.editSlotBuf.data(), st.editSlotBuf.size(), ImGuiInputTextFlags_EnterReturnsTrue);
                        ImGui::SameLine();
                        if (ImGui::Button("Set") || enterPressed)
                        {
                            AssignSlot(app, st, idx, FromUtf8(st.editSlotBuf.data()));
                            ImGui::CloseCurrentPopup();
                        }
                        if (!st.info.matrix.slots.at(idx).empty())
                        {
                            if (ImGui::Button("Clear slot"))
                            {
                                AssignSlot(app, st, idx, L"");
                                ImGui::CloseCurrentPopup();
                            }
                        }
                        ImGui::EndPopup();
                    }

                    ImGui::PopID();
                }
                if (r + 1 < rows)
                {
                    ImGui::Dummy(ImVec2(0.0f, gap - ImGui::GetStyle().ItemSpacing.y));
                }
            }

            if (pendingSwap)
            {
                const auto [src, dst] = *pendingSwap;
                std::swap(st.info.matrix.slots.at(src), st.info.matrix.slots.at(dst));
                std::swap(st.info.slotState.at(src), st.info.slotState.at(dst));
                ApplyMatrixNow(app, st);
            }
        }

        void RenderUi(App& app, DialogState& st)
        {
            const uint64_t now = NowMs();
            if (now - st.infoRefreshedMs > 500)
            {
                st.info = app.GetPairingInfo();
                st.infoRefreshedMs = now;
            }

            const ImGuiViewport* vp = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(vp->WorkPos);
            ImGui::SetNextWindowSize(vp->WorkSize);
            ImGui::Begin("##pair", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);

            // ---- This PC ----
            ImGui::SeparatorText("This PC");
            ImGui::Text("Name: %s", ToUtf8(st.info.localName).c_str());
            const std::string key = ToUtf8(st.info.key);
            const std::string shown = st.showKey ? key : std::string(key.size(), '*');
            ImGui::Text("Security key: %s", shown.c_str());
            ImGui::SameLine();
            ImGui::Checkbox("Show", &st.showKey);
            ImGui::SameLine();
            if (ImGui::Button("Copy"))
            {
                ImGui::SetClipboardText(key.c_str());
            }
            if (!st.info.keyStatus.empty())
            {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "%s", ToUtf8(st.info.keyStatus).c_str());
            }
            if (ImGui::Button("Generate new key"))
            {
                ImGui::OpenPopup("Generate new key?");
            }
            if (ImGui::BeginPopupModal("Generate new key?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            {
                ImGui::TextUnformatted("All other PCs must be re-paired with the new key.");
                if (ImGui::Button("Generate"))
                {
                    app.RequestGenerateKey();
                    st.infoRefreshedMs = 0;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel"))
                {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }

            // ---- Connect ----
            ImGui::SeparatorText("Connect to another PC");
            ImGui::InputText("Remote PC name", st.remoteName.data(), st.remoteName.size());
            ImGui::InputText("Security key##remote", st.remoteKey.data(), st.remoteKey.size(), ImGuiInputTextFlags_Password);
            if (ImGui::Button("Connect"))
            {
                const std::wstring err = app.RequestConnect(FromUtf8(st.remoteName.data()), FromUtf8(st.remoteKey.data()));
                if (!err.empty())
                {
                    st.errorMessage = ToUtf8(err);
                }
                else
                {
                    st.errorMessage.clear();
                    st.remoteKey.fill('\0');
                    st.infoRefreshedMs = 0;
                }
            }

            // ---- Machine layout ----
            ImGui::SeparatorText("Machine layout");
            RenderMachineGrid(app, st);

            bool twoRows = !st.info.matrix.oneRow;
            if (ImGui::Checkbox("Two rows", &twoRows))
            {
                st.info.matrix.oneRow = !twoRows;
                ApplyMatrixNow(app, st);
            }
            ImGui::SameLine();
            if (ImGui::Checkbox("Wrap around", &st.info.matrix.circle))
            {
                ApplyMatrixNow(app, st);
            }
            ImGui::SameLine();
            bool easyMouse = st.info.easyMouseEnabled;
            if (ImGui::Checkbox("Switch at screen edge", &easyMouse))
            {
                st.info.easyMouseEnabled = easyMouse;
                app.RequestSetEasyMouse(easyMouse);
            }

            // ---- Firewall ----
            ImGui::SeparatorText("Firewall");
            ImGui::TextWrapped("If other PCs can't connect, allow TCP 15100\xE2\x80\x93" "15101 in Windows Firewall");
            if (ImGui::Button("Add firewall rule (admin)"))
            {
                app.RequestFirewallRule();
            }

            if (!st.errorMessage.empty())
            {
                ImGui::Separator();
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", st.errorMessage.c_str());
            }

            ImGui::Separator();
            if (ImGui::Button("Close"))
            {
                PostMessageW(st.hwnd, WM_CLOSE, 0, 0);
            }
            ImGui::End();
        }
    }

    PairingDialog::PairingDialog(App& app) :
        m_app(app)
    {
    }

    PairingDialog::~PairingDialog()
    {
        Close();
    }

    void PairingDialog::Show()
    {
        if (!m_finished.load())
        {
            if (const HWND h = m_hwnd.load())
            {
                ShowWindow(h, SW_RESTORE);
                SetForegroundWindow(h);
            }
            return;
        }
        if (m_thread.joinable())
        {
            m_thread.join();
        }
        m_finished.store(false);
        m_thread = std::thread([this]() {
            try
            {
                ThreadMain();
            }
            catch (...)
            {
                Logger::error("MWB: pairing dialog crashed");
            }
            m_hwnd.store(nullptr);
            m_finished.store(true);
        });
    }

    void PairingDialog::Close() noexcept
    {
        if (!m_thread.joinable())
        {
            return;
        }
        if (const HWND h = m_hwnd.load())
        {
            PostMessageW(h, WM_CLOSE, 0, 0);
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kThreadJoinMs);
        while (!m_finished.load() && std::chrono::steady_clock::now() < deadline)
        {
            if (const HWND h = m_hwnd.load())
            {
                PostMessageW(h, WM_CLOSE, 0, 0);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (m_finished.load())
        {
            m_thread.join();
        }
        else
        {
            m_thread.detach();
        }
    }

    void PairingDialog::ThreadMain()
    {
        const HINSTANCE instance = GetModuleHandleW(nullptr);
        static std::once_flag registered;
        std::call_once(registered, [instance]() {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.style = CS_CLASSDC;
            wc.lpfnWndProc = DialogWndProc;
            wc.hInstance = instance;
            wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_MWB_LOGO));
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = kPairingWindowClass;
            RegisterClassExW(&wc);
        });

        auto st = std::make_unique<DialogState>();
        POINT pt{};
        GetCursorPos(&pt);
        const HMONITOR monitor = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
        UINT dpiX = 96;
        UINT dpiY = 96;
        GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
        st->dpiScale = static_cast<float>(dpiX) / 96.0f;
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(monitor, &mi);
        const int w = static_cast<int>(static_cast<float>(kLogicalWidth) * st->dpiScale);
        const int h = static_cast<int>(static_cast<float>(kLogicalHeight) * st->dpiScale);
        const int x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - w) / 2;
        const int y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - h) / 2;

        const std::wstring title = std::wstring(kAppTitle) + L" \u2014 Pair / Setup";
        st->hwnd = CreateWindowExW(0, kPairingWindowClass, title.c_str(), WS_OVERLAPPEDWINDOW, x, y, w, h, nullptr, nullptr, instance, st.get());
        if (st->hwnd == nullptr)
        {
            return;
        }
        m_hwnd.store(st->hwnd);
        if (!CreateDevice(*st))
        {
            DestroyWindow(st->hwnd);
            return;
        }
        ShowWindow(st->hwnd, SW_SHOWNORMAL);
        UpdateWindow(st->hwnd);
        SetForegroundWindow(st->hwnd);

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        constexpr const char* kSegoe = "C:\\Windows\\Fonts\\segoeui.ttf";
        if (GetFileAttributesA(kSegoe) == INVALID_FILE_ATTRIBUTES || io.Fonts->AddFontFromFileTTF(kSegoe, kBaseFontSize) == nullptr)
        {
            io.Fonts->AddFontDefault();
        }
        ApplyStyle(*st);
        ImGui_ImplWin32_Init(st->hwnd);
        ImGui_ImplDX11_Init(st->device.get(), st->context.get());

        bool done = false;
        while (!done)
        {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
            {
                if (msg.message == WM_QUIT)
                {
                    done = true;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (done)
            {
                break;
            }
            if (st->minimized)
            {
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 200, QS_ALLINPUT);
                continue;
            }
            if (st->rescale)
            {
                ApplyStyle(*st);
            }
            if (st->pendingWidth != 0 && st->pendingHeight != 0)
            {
                st->rtv.reset();
                st->swapChain->ResizeBuffers(0, st->pendingWidth, st->pendingHeight, DXGI_FORMAT_UNKNOWN, 0);
                st->pendingWidth = 0;
                st->pendingHeight = 0;
                CreateRenderTarget(*st);
            }

            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();
            RenderUi(m_app, *st);
            ImGui::Render();

            const float clear[4] = { 0.10f, 0.10f, 0.11f, 1.0f };
            ID3D11RenderTargetView* rtv = st->rtv.get();
            if (rtv != nullptr)
            {
                st->context->OMSetRenderTargets(1, &rtv, nullptr);
                st->context->ClearRenderTargetView(rtv, clear);
                ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            }
            st->swapChain->Present(1, 0);
        }

        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        if (IsWindow(st->hwnd))
        {
            DestroyWindow(st->hwnd);
        }
        m_hwnd.store(nullptr);
    }
}
