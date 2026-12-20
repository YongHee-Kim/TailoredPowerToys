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
        constexpr int kLogicalWidth = 560;
        constexpr int kLogicalHeight = 640;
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
            std::array<std::array<char, kTextBuffer>, mwb::MAX_MACHINE> slots{};
            bool oneRow = true;
            bool circle = false;
            bool matrixLoaded = false;
            std::string message;
            bool messageIsError = false;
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

        void StatusDot(bool connected)
        {
            const float r = ImGui::GetTextLineHeight() * 0.3f;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const ImVec2 center(p.x + r + 2.0f, p.y + ImGui::GetFrameHeight() * 0.5f);
            ImGui::GetWindowDrawList()->AddCircleFilled(center, r, connected ? IM_COL32(60, 200, 90, 255) : IM_COL32(150, 150, 150, 255));
            ImGui::Dummy(ImVec2(r * 2.0f + 6.0f, ImGui::GetFrameHeight()));
        }

        void RenderUi(App& app, DialogState& st)
        {
            const uint64_t now = NowMs();
            if (now - st.infoRefreshedMs > 500)
            {
                st.info = app.GetPairingInfo();
                st.infoRefreshedMs = now;
                if (!st.matrixLoaded)
                {
                    for (size_t i = 0; i < mwb::MAX_MACHINE; ++i)
                    {
                        SetBuffer(st.slots.at(i), ToUtf8(st.info.matrix.slots.at(i)));
                    }
                    st.oneRow = st.info.matrix.oneRow;
                    st.circle = st.info.matrix.circle;
                    st.matrixLoaded = true;
                }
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
                st.messageIsError = !err.empty();
                st.message = err.empty() ? std::string("Saved. Connecting...") : ToUtf8(err);
                if (err.empty())
                {
                    st.remoteKey.fill('\0');
                    st.matrixLoaded = false;
                    st.infoRefreshedMs = 0;
                }
            }

            // ---- Matrix ----
            ImGui::SeparatorText("Machine layout");
            for (size_t i = 0; i < mwb::MAX_MACHINE; ++i)
            {
                ImGui::PushID(static_cast<int>(i));
                StatusDot(st.info.slotConnected.at(i));
                ImGui::SameLine();
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() * 4.0f);
                ImGui::InputText("##slot", st.slots.at(i).data(), st.slots.at(i).size());
                ImGui::SameLine();
                if (ImGui::BeginCombo("##pool", nullptr, ImGuiComboFlags_NoPreview))
                {
                    if (ImGui::Selectable("(empty)"))
                    {
                        st.slots.at(i).fill('\0');
                    }
                    for (const auto& name : st.info.poolNames)
                    {
                        const std::string n = ToUtf8(name);
                        if (ImGui::Selectable(n.c_str()))
                        {
                            SetBuffer(st.slots.at(i), n);
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::PopID();
            }
            int rows = st.oneRow ? 0 : 1;
            ImGui::RadioButton("One row", &rows, 0);
            ImGui::SameLine();
            ImGui::RadioButton("Two rows", &rows, 1);
            st.oneRow = rows == 0;
            ImGui::SameLine();
            ImGui::Checkbox("Wrap (circle)", &st.circle);
            if (ImGui::Button("Apply"))
            {
                mwb::MachineMatrix m;
                for (size_t i = 0; i < mwb::MAX_MACHINE; ++i)
                {
                    m.slots.at(i) = std::wstring(mwb::Trim(FromUtf8(st.slots.at(i).data())));
                }
                m.oneRow = st.oneRow;
                m.circle = st.circle;
                app.RequestApplyMatrix(m);
                st.message = "Layout saved.";
                st.messageIsError = false;
            }
            ImGui::SameLine();
            if (ImGui::Button("Reload"))
            {
                st.matrixLoaded = false;
                st.infoRefreshedMs = 0;
            }
            ImGui::Text("%zu machine(s) connected", st.info.connected);

            // ---- Firewall ----
            ImGui::SeparatorText("Firewall");
            ImGui::TextWrapped("If other PCs can't connect, allow TCP 15100\xE2\x80\x93" "15101 in Windows Firewall");
            if (ImGui::Button("Add firewall rule (admin)"))
            {
                app.RequestFirewallRule();
            }

            if (!st.message.empty())
            {
                ImGui::Separator();
                ImGui::TextColored(st.messageIsError ? ImVec4(1.0f, 0.45f, 0.45f, 1.0f) : ImVec4(0.6f, 0.9f, 0.6f, 1.0f), "%s", st.message.c_str());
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
