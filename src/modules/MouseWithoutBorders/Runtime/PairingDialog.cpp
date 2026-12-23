#include "pch.h"

#include "PairingDialog.h"

#include "App.h"
#include "Constants.h"
#include "resource.h"

// The visual identity shared with the settings window (docs/specs/visual-identity.md).
#include <Fonts.h>
#include <PanelLayout.h>
#include <Theme.h>
#include <Views/Widgets.h>

#include <common/logger/logger.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace mwbrt
{
    namespace
    {
        namespace Panel = SettingsGui::Panel;
        namespace Theme = SettingsGui::Theme;
        namespace Widgets = SettingsGui::Views::Widgets;

        constexpr int kLogicalWidth = 660;
        constexpr int kLogicalHeight = 680;
        constexpr int kMinLogicalWidth = 560;
        constexpr int kMinLogicalHeight = 420;
        constexpr float kLabelWidth = 130.0f;
        constexpr int kFramesAfterInput = 8;
        constexpr DWORD kIdleRedrawMs = 510; // Just over the refresh interval of the connection state.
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
            int activeFrames = kFramesAfterInput;
            SettingsGui::AppFonts fonts;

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
            Theme::ApplyOverseerStyle(st.dpiScale);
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
            if (st != nullptr)
            {
                st->activeFrames = kFramesAfterInput;
                st->rescale = Theme::OnWindowMessage(hwnd, msg, wParam) || st->rescale;
            }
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
            case WM_GETMINMAXINFO:
                if (st != nullptr)
                {
                    auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
                    limits->ptMinTrackSize.x = static_cast<LONG>(static_cast<float>(kMinLogicalWidth) * st->dpiScale);
                    limits->ptMinTrackSize.y = static_cast<LONG>(static_cast<float>(kMinLogicalHeight) * st->dpiScale);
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

        const char* TextForSlotState(SlotState state) noexcept
        {
            switch (state)
            {
            case SlotState::Local:
                return "This PC";
            case SlotState::Connected:
                return "Connected";
            case SlotState::Offline:
                return "Not connected";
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
            const float rounding = 2.0f * scale;
            const auto& p = Theme::GetOverseerPalette();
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

                    const bool clicked = ImGui::InvisibleButton("##tile", ImVec2(tileW, tileH), ImGuiButtonFlags_EnableNav);
                    const bool hovered = ImGui::IsItemHovered();

                    const SlotState state = st.info.slotState.at(idx);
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

                    // A used slot is filled, an empty one is only an outline. This PC has a yellow border.
                    const bool used = !nameUtf8.empty();
                    const bool lit = hovered || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible);
                    if (used || lit)
                    {
                        dl->AddRectFilled(tileMin, tileMax, Theme::ToU32(used ? p.bgRaised : p.bgPanel), rounding);
                    }
                    const ImVec4& border = isDropHover ? p.fgHot : state == SlotState::Local ? p.fgPrimary : lit ? p.fgMid : p.lineDim;
                    dl->AddRect(tileMin, tileMax, Theme::ToU32(border), rounding, 0, (isDropHover ? 2.0f : 1.0f) * scale);

                    // Slot number (1..4, matching Ctrl+Alt+F1..F4).
                    const std::string number = std::to_string(idx + 1);
                    dl->AddText(ImVec2(tileMin.x + 8.0f * scale, tileMin.y + 6.0f * scale), Theme::ToU32(p.fgMid), number.c_str());

                    // Connection: a full dot when connected, a ring when not. The text under the name says the same.
                    const ImVec2 dotCenter(tileMax.x - 13.0f * scale, tileMin.y + 14.0f * scale);
                    if (used && state == SlotState::Connected)
                    {
                        dl->AddCircleFilled(dotCenter, 4.5f * scale, Theme::ToU32(p.fgPrimary));
                    }
                    else if (used && state == SlotState::Offline)
                    {
                        dl->AddCircle(dotCenter, 4.0f * scale, Theme::ToU32(p.stateWarn), 0, 1.5f * scale);
                    }

                    if (used)
                    {
                        const float lineHeight = ImGui::GetTextLineHeight();
                        const float textY = std::floor(tileMin.y + (tileH - lineHeight * 2.0f) * 0.5f + 5.0f * scale);
                        const std::string name = Widgets::Ellipsize(nameUtf8, tileW - 16.0f * scale);
                        const std::string status = Widgets::Ellipsize(TextForSlotState(state), tileW - 16.0f * scale);
                        const auto centred = [&](const std::string& text, float y, const ImVec4& color) {
                            dl->AddText(ImVec2(std::floor(tileMin.x + (tileW - ImGui::CalcTextSize(text.c_str()).x) * 0.5f), y), Theme::ToU32(color), text.c_str());
                        };
                        centred(name, textY, p.fgHot);
                        centred(status, textY + lineHeight, state == SlotState::Offline ? p.stateWarn : p.fgMid);
                    }
                    else
                    {
                        const ImVec2 center((tileMin.x + tileMax.x) * 0.5f, (tileMin.y + tileMax.y) * 0.5f);
                        const float arm = 7.0f * scale;
                        const ImU32 color = Theme::ToU32(p.fgMid);
                        dl->AddLine(ImVec2(center.x - arm, center.y), ImVec2(center.x + arm, center.y), color, 1.5f * scale);
                        dl->AddLine(ImVec2(center.x, center.y - arm), ImVec2(center.x, center.y + arm), color, 1.5f * scale);
                    }

                    if (hovered && ImGui::GetDragDropPayload() == nullptr)
                    {
                        if (nameUtf8.empty())
                        {
                            ImGui::SetTooltip("Slot %zu: empty\nClick to choose a PC, or drop one here", idx + 1);
                        }
                        else
                        {
                            ImGui::SetTooltip("Slot %zu: %s (%s)\nDrag to move it, click to change it", idx + 1, nameUtf8.c_str(), TextForSlotState(state));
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

        // A label at the left and a text field that fills the rest of the line.
        template<size_t N>
        void TextField(const char* label, const char* id, std::array<char, N>& buffer, float scale, ImGuiInputTextFlags flags = 0)
        {
            const float x = ImGui::GetCursorPosX();
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, Theme::GetOverseerPalette().fgMid);
            ImGui::TextUnformatted(label);
            ImGui::PopStyleColor();
            ImGui::SameLine(x + kLabelWidth * scale);
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputText(id, buffer.data(), buffer.size(), flags);
        }

        void RenderGenerateKeyDialog(App& app, DialogState& st)
        {
            if (!Widgets::BeginDialog("Generate new key?", st.dpiScale))
            {
                return;
            }
            ImGui::TextWrapped("Every other PC must be paired again with the new key.");
            ImGui::Spacing();
            const ImVec2 size(Widgets::DialogButtonWidth("Generate", st.dpiScale), 0.0f);
            Widgets::AlignRight(size.x * 2.0f + ImGui::GetStyle().ItemSpacing.x);
            bool close = ImGui::Button("Cancel", size);
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            if (Widgets::PrimaryButton("Generate", size))
            {
                app.RequestGenerateKey();
                st.infoRefreshedMs = 0;
                close = true;
            }
            if (close || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        void RenderThisPc(App& app, DialogState& st)
        {
            const auto& p = Theme::GetOverseerPalette();
            const float scale = st.dpiScale;
            Widgets::SectionHeading(st.fonts.Display(), "This PC", scale);
            Widgets::DetailRow("Name", ToUtf8(st.info.localName), kLabelWidth * scale);
            const std::string key = ToUtf8(st.info.key);
            Widgets::DetailRow("Security key", st.showKey ? key : std::string(key.size(), '*'), kLabelWidth * scale);
            if (!st.info.keyStatus.empty())
            {
                ImGui::PushStyleColor(ImGuiCol_Text, p.stateWarn);
                ImGui::TextWrapped("%s", ToUtf8(st.info.keyStatus).c_str());
                ImGui::PopStyleColor();
            }
            if (ImGui::Button("Copy key"))
            {
                ImGui::SetClipboardText(key.c_str());
            }
            ImGui::SameLine();
            if (ImGui::Button("Generate new key"))
            {
                ImGui::OpenPopup("Generate new key?");
            }
            ImGui::SameLine();
            Widgets::Switch("Show key", &st.showKey, scale);
            RenderGenerateKeyDialog(app, st);
        }

        void RenderConnect(App& app, DialogState& st)
        {
            const float scale = st.dpiScale;
            Widgets::SectionHeading(st.fonts.Display(), "Connect to another PC", scale);
            TextField("PC name", "##remote_name", st.remoteName, scale);
            TextField("Security key", "##remote_key", st.remoteKey, scale, ImGuiInputTextFlags_Password);
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + kLabelWidth * scale);
            if (Widgets::PrimaryButton("Connect", ImVec2(Widgets::DialogButtonWidth("Connect", scale), 0.0f)))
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
            if (!st.errorMessage.empty())
            {
                ImGui::PushStyleColor(ImGuiCol_Text, Theme::GetOverseerPalette().stateError);
                ImGui::TextWrapped("%s", st.errorMessage.c_str());
                ImGui::PopStyleColor();
            }
        }

        void RenderLayout(App& app, DialogState& st)
        {
            const float scale = st.dpiScale;
            Widgets::SectionHeading(st.fonts.Display(), "PC layout", scale);
            RenderMachineGrid(app, st);

            bool twoRows = !st.info.matrix.oneRow;
            if (Widgets::Switch("Two rows", &twoRows, scale))
            {
                st.info.matrix.oneRow = !twoRows;
                ApplyMatrixNow(app, st);
            }
            ImGui::SameLine();
            if (Widgets::Switch("Wrap around", &st.info.matrix.circle, scale))
            {
                ApplyMatrixNow(app, st);
            }
            ImGui::SameLine();
            bool easyMouse = st.info.easyMouseEnabled;
            if (Widgets::Switch("Switch at screen edge", &easyMouse, scale))
            {
                st.info.easyMouseEnabled = easyMouse;
                app.RequestSetEasyMouse(easyMouse);
            }
        }

        void RenderFooter(const DialogState& st, const ImVec2& pos, const ImVec2& size)
        {
            const auto& p = Theme::GetOverseerPalette();
            const float scale = st.dpiScale;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddLine(pos, ImVec2(pos.x + size.x, pos.y), Theme::ToU32(p.lineDim), std::max(1.0f, std::floor(scale)));

            const float width = Widgets::DialogButtonWidth("Close", scale);
            const float height = std::floor(25.0f * scale);
            const std::string hint = Widgets::Ellipsize("Click a slot to change it. Drag a PC to move it.", size.x - width - 40.0f * scale);
            dl->AddText(ImVec2(pos.x + 16.0f * scale, std::floor(pos.y + (size.y - ImGui::GetFontSize()) * 0.5f)), Theme::ToU32(p.fgMid), hint.c_str());
            ImGui::SetCursorPos(ImVec2(pos.x + size.x - width - 12.0f * scale, std::floor(pos.y + (size.y - height) * 0.5f)));
            if (ImGui::Button("Close", ImVec2(width, height)))
            {
                PostMessageW(st.hwnd, WM_CLOSE, 0, 0);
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

            const auto& p = Theme::GetOverseerPalette();
            const float scale = st.dpiScale;
            const ImVec2 size = ImGui::GetIO().DisplaySize;
            const float footer = std::floor(Panel::kFooterHeight * scale);
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(size);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            ImGui::Begin("##pair", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
            ImGui::PopStyleVar();

            ImGui::PushStyleColor(ImGuiCol_ChildBg, p.bgVoid);
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Panel::kBodyPaddingX * scale, Panel::kBodyPaddingY * scale));
            ImGui::BeginChild("##body", ImVec2(size.x, size.y - footer), ImGuiChildFlags_AlwaysUseWindowPadding);
            ImGui::PopStyleVar(2);
            ImGui::PopStyleColor();

            const ImVec2 sectionGap(0.0f, (Panel::kHeadingGap - 8.0f) * scale);
            RenderThisPc(app, st);
            ImGui::Dummy(sectionGap);
            RenderConnect(app, st);
            ImGui::Dummy(sectionGap);
            RenderLayout(app, st);
            ImGui::Dummy(sectionGap);
            Widgets::SectionHeading(st.fonts.Display(), "Firewall", scale);
            ImGui::TextWrapped("If other PCs can't connect, allow TCP ports 15100 and 15101 in Windows Firewall.");
            if (ImGui::Button("Add firewall rule (admin)"))
            {
                app.RequestFirewallRule();
            }
            ImGui::EndChild();

            RenderFooter(st, ImVec2(0.0f, size.y - footer), ImVec2(size.x, footer));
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
        Theme::ApplyOverseerWindowChrome(st->hwnd);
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
        io.ConfigInputTextCursorBlink = false; // An idle window then draws nothing new.
        st->fonts.LoadEmbeddedFonts(instance);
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
            if (st->activeFrames > 0)
            {
                --st->activeFrames;
            }
            else if (MsgWaitForMultipleObjects(0, nullptr, FALSE, kIdleRedrawMs, QS_ALLINPUT) != WAIT_TIMEOUT)
            {
                continue; // Input: handle it first. After a timeout, draw one frame with the latest connection state.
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

            const ImVec4 clear = Theme::GetOverseerPalette().bgVoid;
            ID3D11RenderTargetView* rtv = st->rtv.get();
            if (rtv != nullptr)
            {
                st->context->OMSetRenderTargets(1, &rtv, nullptr);
                st->context->ClearRenderTargetView(rtv, &clear.x);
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
