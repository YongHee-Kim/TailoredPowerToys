#include "pch.h"

#include "GuideWindow.h"
#include "ShortcutGuideResource.h"

#include "../../../settings-ui/SettingsUI/Fonts.h"
#include "../../../settings-ui/SettingsUI/JsonDoc.h"
#include "../../../settings-ui/SettingsUI/PanelLayout.h"
#include "../../../settings-ui/SettingsUI/Theme.h"

#include <imgui_internal.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace ShortcutGuide
{
    namespace
    {
        using SettingsGui::Utf8ToWide;
        using SettingsGui::WideToUtf8;
        using SettingsGui::Theme::GetOverseerPalette;
        using SettingsGui::Theme::ToU32;
        using namespace SettingsGui::Panel;

        constexpr wchar_t kWindowClassName[] = L"PowerToys_ShortcutGuide_UI";
        constexpr wchar_t kWindowTitle[] = L"Shortcut Guide";
        constexpr char kWindowsStem[] = "_windows";

        // Logical pixels, scaled by the monitor DPI.
        constexpr float kWindowWidth = 1040.0f;
        constexpr float kWindowHeight = 680.0f;
        constexpr float kMinWindowWidth = 620.0f;
        constexpr float kMinWindowHeight = 380.0f;
        constexpr float kResizeBorder = 6.0f;
        constexpr float kTitleSize = 30.0f;

        constexpr DWORD kPollMs = 50;
        constexpr ULONGLONG kFileCheckMs = 1000;
        constexpr int kActiveBurstFrames = 3;
        constexpr DWORD kMinFrameMs = 16; // Mouse input can arrive 1000 times a second.
        // In a shorter context, an Essentials list would only repeat what is already on screen.
        constexpr size_t kEssentialsMinShortcuts = 12;

        enum class GuideTab
        {
            App,
            Windows
        };

        // One heading or shortcut in the column layout.
        struct LayoutItem
        {
            const char* heading = nullptr;
            const Shortcut* shortcut = nullptr;
        };

        bool IsWinKeyDown() noexcept
        {
            return ((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) != 0;
        }

        bool IsMouseButtonDown() noexcept
        {
            return ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) | GetAsyncKeyState(VK_MBUTTON)) & 0x8000) != 0;
        }

        // True when letters were typed that ImGui has not put in the search box yet.
        bool HasPendingText()
        {
            const auto& events = ImGui::GetCurrentContext()->InputEventsQueue;
            return std::any_of(events.begin(), events.end(), [](const ImGuiInputEvent& event) { return event.Type == ImGuiInputEventType_Text; });
        }

        bool CopyToClipboard(HWND owner, std::string_view utf8)
        {
            std::string text;
            for (const char ch : utf8)
            {
                if (ch == '\n')
                {
                    text.push_back('\r');
                }
                text.push_back(ch);
            }
            const std::wstring wide = Utf8ToWide(text);

            if (!OpenClipboard(owner))
            {
                return false;
            }
            const auto closeClipboard = wil::scope_exit([] { CloseClipboard(); });
            EmptyClipboard();
            const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
            wil::unique_hglobal memory(GlobalAlloc(GMEM_MOVEABLE, bytes));
            void* target = memory ? GlobalLock(memory.get()) : nullptr;
            if (target == nullptr)
            {
                return false;
            }
            std::memcpy(target, wide.c_str(), bytes);
            GlobalUnlock(memory.get());
            if (SetClipboardData(CF_UNICODETEXT, memory.get()) == nullptr)
            {
                return false;
            }
            memory.release(); // The clipboard owns it now.
            return true;
        }

        std::string ReadClipboard(HWND owner)
        {
            if (!OpenClipboard(owner))
            {
                return {};
            }
            const auto closeClipboard = wil::scope_exit([] { CloseClipboard(); });
            const HANDLE data = GetClipboardData(CF_UNICODETEXT);
            const auto* text = data != nullptr ? static_cast<const wchar_t*>(GlobalLock(data)) : nullptr;
            if (text == nullptr)
            {
                return {};
            }
            const std::string utf8 = WideToUtf8(std::wstring_view(text, wcsnlen(text, GlobalSize(data) / sizeof(wchar_t))));
            GlobalUnlock(data);
            return utf8;
        }

        class GuideWindow
        {
        public:
            GuideWindow(const GuideWindowOptions& options, GuideStore& store) :
                m_options(options), m_store(store)
            {
            }

            bool Create();
            std::wstring Run();
            void Destroy();

        private:
            static LRESULT CALLBACK WndProcThunk(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
            LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
            LRESULT HitTest(POINT screenPoint) const;
            bool HandleKey(WPARAM key, bool ctrl, bool shift);
            void Poll();
            void Close(const wchar_t* reason);

            bool InitDevice();
            void CreateRenderTarget();
            void RenderFrame();

            void ReloadAppGuide();
            void SwitchTab(GuideTab tab);
            void SelectContext(size_t index);
            void StepContext(int delta);
            void ClearSearch();
            void CopyPrompt();
            void ImportClipboard();

            bool HasApp() const noexcept { return m_options.app.has_value(); }
            const Guide* CurrentGuide() const noexcept;
            size_t& CurrentContext() noexcept { return m_tab == GuideTab::App ? m_appContext : m_windowsContext; }
            std::string CurrentStem() const { return m_tab == GuideTab::App ? GuideStem(m_exeName) : std::string(kWindowsStem); }
            bool PromptVisible() const noexcept { return m_tab == GuideTab::App && (m_showPrompt || !m_appGuide.guide); }
            size_t RestoreContext(const Guide& guide, const std::string& stem) const;

            float S(float logical) const noexcept { return logical * m_scale; }
            std::string Ellipsize(std::string_view text, float maxWidth) const;

            void DrawUi();
            void DrawHeader(const ImVec2& size);
            void DrawRail(const Guide& guide, const SearchQuery& query, const ImVec2& pos, const ImVec2& size);
            void DrawShortcuts(const Guide& guide, const SearchQuery& query);
            void DrawColumns(const std::vector<LayoutItem>& items, const SearchQuery& query);
            void DrawRow(const Shortcut& shortcut, const SearchQuery& query, const ImVec2& pos, float width, float height);
            void DrawPrompt();
            void DrawFooter(const ImVec2& pos, const ImVec2& size);

            float KeyWidth(const std::string& key) const;
            float BindingWidth(const Binding& binding) const;
            float KeysWidth(const Shortcut& shortcut) const;
            void DrawBinding(const Binding& binding, ImVec2 pos) const;
            float RowHeight(const Shortcut& shortcut, float width) const;
            static std::string RowName(const Shortcut& shortcut) { return shortcut.unverified ? shortcut.name + " (?)" : shortcut.name; }

            const GuideWindowOptions& m_options;
            GuideStore& m_store;

            HWND m_hwnd = nullptr;
            Microsoft::WRL::ComPtr<ID3D11Device> m_device;
            Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
            Microsoft::WRL::ComPtr<IDXGISwapChain> m_swapChain;
            Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_renderTarget;
            SettingsGui::AppFonts m_fonts;
            float m_scale = 1.0f;
            bool m_imguiReady = false;
            bool m_rendering = false;

            std::string m_exeName;
            std::string m_appTitle;
            std::string m_appVersion;
            LoadedGuide m_appGuide;
            LoadedGuide m_windowsGuide;

            GuideTab m_tab = GuideTab::Windows;
            size_t m_appContext = 0;
            size_t m_windowsContext = 0;
            bool m_showPrompt = false; // "Update" was chosen for an app that already has shortcuts.
            std::string m_promptText;
            std::string m_statusText;
            bool m_statusIsError = false;

            std::array<char, 256> m_search{};
            ImGuiID m_searchId = 0;
            bool m_focusSearch = true;
            bool m_scrollToTop = false;
            bool m_bodyScrolls = false;
            bool m_revealContext = true;
            float m_pendingScroll = 0.0f; // In pages.

            bool m_pinned = false;
            bool m_closeOnWinRelease = false;
            bool m_mouseWasDown = false;
            bool m_ignoreRepeatedChars = true; // The opening hotkey may still be held down.
            int m_activeFrames = kActiveBurstFrames;
            ULONGLONG m_nextFileCheck = 0;
            std::vector<RECT> m_dragAreas; // Client pixels that move the window.
            std::wstring m_closeReason;
        };

        // ---- Data ----

        const Guide* GuideWindow::CurrentGuide() const noexcept
        {
            const LoadedGuide& loaded = m_tab == GuideTab::App ? m_appGuide : m_windowsGuide;
            return loaded.guide ? &*loaded.guide : nullptr;
        }

        size_t GuideWindow::RestoreContext(const Guide& guide, const std::string& stem) const
        {
            const std::string last = m_store.LastContext(stem);
            for (size_t i = 0; i < guide.contexts.size(); ++i)
            {
                if (guide.contexts[i].name == last)
                {
                    return i;
                }
            }
            return 0;
        }

        void GuideWindow::ReloadAppGuide()
        {
            if (!HasApp())
            {
                return;
            }

            m_appGuide = m_store.LoadForExe(m_exeName);
            m_appTitle = WideToUtf8(m_options.app->displayName);
            m_appContext = 0;
            if (m_appGuide.guide)
            {
                if (!m_appGuide.guide->appName.empty())
                {
                    m_appTitle = m_appGuide.guide->appName;
                }
                m_appContext = RestoreContext(*m_appGuide.guide, GuideStem(m_exeName));
            }

            m_promptText = BuildPrompt({
                .appName = m_appTitle,
                .exeName = m_exeName,
                .exePath = WideToUtf8(PathWithVariables(m_options.app->exePath)),
                .appVersion = m_appVersion,
                .outputPath = WideToUtf8(PathWithVariables(m_store.UserFile(m_exeName).wstring())),
                .previousAttempts = m_appGuide.failedAttempts,
            });
            m_revealContext = true;
            m_scrollToTop = true;
        }

        void GuideWindow::ClearSearch()
        {
            m_search.fill('\0');
            m_focusSearch = true;
            m_scrollToTop = true;
            // An active input keeps its own copy of the text, so tell it to read the buffer again.
            if (ImGuiInputTextState* state = ImGui::GetInputTextState(m_searchId))
            {
                state->ReloadUserBufAndMoveToEnd();
            }
        }

        void GuideWindow::SwitchTab(GuideTab tab)
        {
            if (tab == GuideTab::App && !HasApp())
            {
                return;
            }
            m_tab = tab;
            m_showPrompt = false;
            m_statusText.clear();
            m_revealContext = true;
            ClearSearch();
        }

        void GuideWindow::SelectContext(size_t index)
        {
            const Guide* guide = CurrentGuide();
            if (guide == nullptr || index >= guide->contexts.size())
            {
                return;
            }
            CurrentContext() = index;
            m_store.SetLastContext(CurrentStem(), guide->contexts[index].name);
            m_revealContext = true;
            ClearSearch();
        }

        void GuideWindow::StepContext(int delta)
        {
            const Guide* guide = CurrentGuide();
            if (guide == nullptr || PromptVisible() || guide->contexts.size() < 2)
            {
                return;
            }
            const auto count = static_cast<int>(guide->contexts.size());
            SelectContext(static_cast<size_t>((static_cast<int>(CurrentContext()) + delta + count) % count));
        }

        void GuideWindow::CopyPrompt()
        {
            m_statusIsError = !CopyToClipboard(m_hwnd, m_promptText);
            m_statusText = m_statusIsError ? "Another app is using the clipboard. Try again." : "Prompt copied. Paste it into your model.";
        }

        void GuideWindow::ImportClipboard()
        {
            m_statusText = m_store.ImportForExe(m_exeName, ReadClipboard(m_hwnd));
            m_statusIsError = !m_statusText.empty();
            if (!m_statusIsError)
            {
                m_showPrompt = false;
                ReloadAppGuide();
                ClearSearch();
            }
        }

        // ---- Drawing helpers ----

        std::string GuideWindow::Ellipsize(std::string_view text, float maxWidth) const
        {
            if (ImGui::CalcTextSize(text.data(), text.data() + text.size()).x <= maxWidth)
            {
                return std::string(text);
            }
            std::string shortened(text);
            while (!shortened.empty())
            {
                // Remove one whole UTF-8 character.
                while (!shortened.empty() && (static_cast<unsigned char>(shortened.back()) & 0xC0U) == 0x80U)
                {
                    shortened.pop_back();
                }
                if (!shortened.empty())
                {
                    shortened.pop_back();
                }
                if (const std::string candidate = shortened + "..."; ImGui::CalcTextSize(candidate.c_str()).x <= maxWidth)
                {
                    return candidate;
                }
            }
            return {};
        }

        float GuideWindow::KeyWidth(const std::string& key) const
        {
            return std::max(S(kKeyHeight), ImGui::CalcTextSize(key.c_str()).x + S(12.0f));
        }

        float GuideWindow::BindingWidth(const Binding& binding) const
        {
            float width = 0.0f;
            for (size_t c = 0; c < binding.chords.size(); ++c)
            {
                if (c > 0)
                {
                    width += ImGui::CalcTextSize("then").x + S(12.0f);
                }
                for (const std::string& key : binding.chords[c].keys)
                {
                    width += KeyWidth(key) + S(kKeyGap);
                }
                width -= S(kKeyGap);
            }
            return width;
        }

        float GuideWindow::KeysWidth(const Shortcut& shortcut) const
        {
            float width = 0.0f;
            for (const Binding& binding : shortcut.bindings)
            {
                width = std::max(width, BindingWidth(binding));
            }
            return width;
        }

        void GuideWindow::DrawBinding(const Binding& binding, ImVec2 pos) const
        {
            const auto& palette = GetOverseerPalette();
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const float height = S(kKeyHeight);
            const float textY = pos.y + (height - ImGui::GetFontSize()) * 0.5f;

            for (size_t c = 0; c < binding.chords.size(); ++c)
            {
                if (c > 0)
                {
                    draw->AddText(ImVec2(pos.x + S(6.0f) - S(kKeyGap), textY), ToU32(palette.fgMid), "then");
                    pos.x += ImGui::CalcTextSize("then").x + S(12.0f) - S(kKeyGap);
                }
                for (const std::string& key : binding.chords[c].keys)
                {
                    const bool modifier = key == "Ctrl" || key == "Alt" || key == "Shift" || key == "Win";
                    const float width = KeyWidth(key);
                    const ImVec2 end(pos.x + width, pos.y + height);
                    draw->AddRectFilled(pos, end, ToU32(modifier ? palette.bgPanel : palette.bgRaised), S(3.0f));
                    draw->AddRect(pos, end, ToU32(modifier ? palette.lineDim : palette.fgMid), S(3.0f));
                    const float textWidth = ImGui::CalcTextSize(key.c_str()).x;
                    draw->AddText(ImVec2(pos.x + (width - textWidth) * 0.5f, textY), ToU32(modifier ? palette.fgMid : palette.fgHot), key.c_str());
                    pos.x += width + S(kKeyGap);
                }
            }
        }

        float GuideWindow::RowHeight(const Shortcut& shortcut, float width) const
        {
            const float keysHeight = static_cast<float>(shortcut.bindings.size()) * S(kKeyHeight + kKeyGap) - S(kKeyGap);
            const std::string name = RowName(shortcut);
            const float nameWidth = width - KeysWidth(shortcut) - S(12.0f);
            if (nameWidth < S(kMinNameWidth))
            {
                // The keys go on their own line under the name.
                return ImGui::CalcTextSize(name.c_str(), nullptr, false, width).y + S(4.0f) + keysHeight + S(8.0f);
            }
            const float nameHeight = ImGui::CalcTextSize(name.c_str(), nullptr, false, nameWidth).y;
            return std::max({ S(kRowHeight), nameHeight + S(8.0f), keysHeight + S(7.0f) });
        }

        void GuideWindow::DrawRow(const Shortcut& shortcut, const SearchQuery& query, const ImVec2& pos, float width, float height)
        {
            const auto& palette = GetOverseerPalette();
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const float keysHeight = static_cast<float>(shortcut.bindings.size()) * S(kKeyHeight + kKeyGap) - S(kKeyGap);
            const std::string name = RowName(shortcut);

            float nameWidth = width - KeysWidth(shortcut) - S(12.0f);
            const bool stacked = nameWidth < S(kMinNameWidth);
            if (stacked)
            {
                nameWidth = width;
            }
            const ImVec2 nameSize = ImGui::CalcTextSize(name.c_str(), nullptr, false, nameWidth);
            const ImVec2 namePos(pos.x, stacked ? pos.y + S(4.0f) : pos.y + (height - nameSize.y) * 0.5f);
            draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), namePos, ToU32(palette.fgHot), name.c_str(), nullptr, nameWidth);

            // Mark the match when the name fits on one line.
            if (const size_t match = query.Empty() ? std::string::npos : query.FindInName(shortcut.name);
                match != std::string::npos && nameSize.y < ImGui::GetFontSize() * 1.5f)
            {
                const char* first = name.c_str() + match;
                const char* last = first + query.Length();
                const float x = namePos.x + ImGui::CalcTextSize(name.c_str(), first).x;
                const float w = ImGui::CalcTextSize(first, last).x;
                const float underline = namePos.y + ImGui::GetFontSize();
                draw->AddText(ImVec2(x, namePos.y), ToU32(palette.fgPrimary), first, last);
                draw->AddLine(ImVec2(x, underline), ImVec2(x + w, underline), ToU32(palette.fgPrimary), S(1.0f));
            }

            float y = stacked ? namePos.y + nameSize.y + S(4.0f) : pos.y + (height - keysHeight) * 0.5f;
            for (const Binding& binding : shortcut.bindings)
            {
                DrawBinding(binding, ImVec2(pos.x + width - BindingWidth(binding), y));
                y += S(kKeyHeight + kKeyGap);
            }
        }

        void GuideWindow::DrawColumns(const std::vector<LayoutItem>& items, const SearchQuery& query)
        {
            if (items.empty())
            {
                return;
            }

            const auto& palette = GetOverseerPalette();
            const float available = ImGui::GetContentRegionAvail().x;
            const float gap = S(kColumnGap);
            const int columns = CountColumns(available, S(kMinColumnWidth), gap);
            const float width = std::floor((available - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns));

            std::vector<FlowItem> flowItems;
            flowItems.reserve(items.size());
            for (const LayoutItem& item : items)
            {
                const bool heading = item.shortcut == nullptr;
                flowItems.push_back({ .height = heading ? S(kHeadingHeight) : RowHeight(*item.shortcut, width),
                                      .gapBefore = heading ? S(kHeadingGap) : 0.0f,
                                      .heading = heading });
            }

            const Flow flow = FlowColumns(flowItems, columns);
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const float clipTop = ImGui::GetWindowPos().y;
            const float clipBottom = clipTop + ImGui::GetWindowSize().y;
            for (const FlowPlacement& placement : flow.placements)
            {
                const LayoutItem& item = items[placement.item];
                const float height = flowItems[placement.item].height;
                const ImVec2 pos(origin.x + static_cast<float>(placement.column) * (width + gap), origin.y + placement.y);
                if (pos.y > clipBottom || pos.y + height < clipTop)
                {
                    continue;
                }
                if (item.shortcut != nullptr)
                {
                    DrawRow(*item.shortcut, query, pos, width, height);
                    continue;
                }
                ImGui::PushFont(m_fonts.Display(), kHeadingSize);
                ImDrawList* draw = ImGui::GetWindowDrawList();
                draw->AddText(pos, ToU32(palette.fgPrimary), Ellipsize(item.heading, width).c_str());
                ImGui::PopFont();
                const float lineY = std::floor(pos.y + S(kHeadingSize + 5.0f));
                draw->AddLine(ImVec2(pos.x, lineY), ImVec2(pos.x + width, lineY), ToU32(palette.lineDim), S(1.0f));
            }
            ImGui::Dummy(ImVec2(available, flow.height + S(12.0f)));
        }

        // ---- Views ----

        void GuideWindow::DrawHeader(const ImVec2& size)
        {
            const auto& palette = GetOverseerPalette();
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const float height = S(kHeaderHeight);
            float x = 0.0f;

            ImGui::PushFont(m_fonts.Display(), SettingsGui::AppFonts::kDisplayBaseSize);
            const auto drawTab = [&](const char* id, const std::string& title, GuideTab tab) {
                const std::string label = Ellipsize(title, S(260.0f));
                const float width = ImGui::CalcTextSize(label.c_str()).x + S(36.0f);
                ImGui::SetCursorPos(ImVec2(x, 0.0f));
                const bool clicked = ImGui::InvisibleButton(id, ImVec2(width, height));
                const bool hovered = ImGui::IsItemHovered();
                const bool selected = m_tab == tab;
                if (selected)
                {
                    draw->AddRectFilled(ImVec2(x, 0.0f), ImVec2(x + width, height), ToU32(palette.bgPanel));
                    draw->AddRectFilled(ImVec2(x, height - S(3.0f)), ImVec2(x + width, height), ToU32(palette.fgPrimary));
                }
                draw->AddText(ImVec2(x + S(18.0f), (height - ImGui::GetFontSize()) * 0.5f), ToU32(selected ? palette.fgPrimary : hovered ? palette.fgHot : palette.fgMid), label.c_str());
                x += width;
                draw->AddLine(ImVec2(x, 0.0f), ImVec2(x, height), ToU32(palette.lineDim), S(1.0f));
                return clicked;
            };
            const bool appClicked = HasApp() && drawTab("##app", m_appTitle, GuideTab::App);
            const bool windowsClicked = drawTab("##windows", "Windows", GuideTab::Windows);
            ImGui::PopFont();

            // Pin, at the right edge.
            const char* pinLabel = m_pinned ? "Pinned" : "Pin";
            const float pinWidth = ImGui::CalcTextSize("Pinned").x + S(28.0f);
            const float pinX = size.x - pinWidth;
            ImGui::SetCursorPos(ImVec2(pinX, 0.0f));
            if (ImGui::InvisibleButton("##pin", ImVec2(pinWidth, height)))
            {
                m_pinned = !m_pinned;
            }
            const bool pinHovered = ImGui::IsItemHovered();
            if (pinHovered)
            {
                ImGui::SetTooltip("Keep the guide open while you work (Ctrl+P)");
            }
            if (m_pinned)
            {
                draw->AddRectFilled(ImVec2(pinX, 0.0f), ImVec2(size.x, height), ToU32(palette.accentFill));
            }
            draw->AddLine(ImVec2(pinX, 0.0f), ImVec2(pinX, height), ToU32(palette.lineDim), S(1.0f));
            draw->AddText(
                ImVec2(pinX + (pinWidth - ImGui::CalcTextSize(pinLabel).x) * 0.5f, (height - ImGui::GetFontSize()) * 0.5f),
                ToU32(m_pinned ? palette.onAccent : pinHovered ? palette.fgHot : palette.fgMid),
                pinLabel);

            // Search takes the space between, up to a limit. The rest moves the window.
            float dragStart = x;
            if (!PromptVisible() && CurrentGuide() != nullptr)
            {
                const float searchWidth = std::min(S(kSearchWidth), pinX - x - S(24.0f));
                if (searchWidth > S(80.0f))
                {
                    ImGui::SetCursorPos(ImVec2(x + S(8.0f), (height - ImGui::GetFrameHeight()) * 0.5f));
                    ImGui::SetNextItemWidth(searchWidth);
                    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
                    ImGui::PushStyleColor(ImGuiCol_TextDisabled, palette.fgMid);
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
                    if (m_focusSearch)
                    {
                        ImGui::SetKeyboardFocusHere();
                        m_focusSearch = false;
                    }
                    if (ImGui::InputTextWithHint("##search", "Search by name or keys, e.g. ctrl shift s", m_search.data(), m_search.size()))
                    {
                        m_scrollToTop = true;
                    }
                    m_searchId = ImGui::GetItemID();
                    // Typing always searches, even after a click elsewhere in the guide.
                    if (!ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && GetForegroundWindow() == m_hwnd)
                    {
                        m_focusSearch = true;
                        m_activeFrames = std::max(m_activeFrames, 2);
                    }
                    ImGui::PopStyleVar();
                    ImGui::PopStyleColor(2);
                    dragStart = x + S(8.0f) + searchWidth;
                }
            }
            m_dragAreas.push_back({ static_cast<LONG>(dragStart), 0, static_cast<LONG>(pinX), static_cast<LONG>(height) });
            draw->AddLine(ImVec2(0.0f, height), ImVec2(size.x, height), ToU32(palette.lineDim), S(1.0f));

            if (appClicked)
            {
                SwitchTab(GuideTab::App);
            }
            if (windowsClicked)
            {
                SwitchTab(GuideTab::Windows);
            }
        }

        void GuideWindow::DrawRail(const Guide& guide, const SearchQuery& query, const ImVec2& pos, const ImVec2& size)
        {
            const auto& palette = GetOverseerPalette();
            ImGui::GetWindowDrawList()->AddLine(ImVec2(pos.x + size.x, pos.y), ImVec2(pos.x + size.x, pos.y + size.y), ToU32(palette.lineDim), S(1.0f));

            ImGui::SetCursorPos(pos);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(8.0f), S(8.0f)));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
            // A separate scroll position for each guide.
            ImGui::BeginChild(m_tab == GuideTab::App ? "##rail_app" : "##rail_windows", ImVec2(size.x - S(1.0f), size.y), ImGuiChildFlags_AlwaysUseWindowPadding);
            ImDrawList* draw = ImGui::GetWindowDrawList();

            std::optional<size_t> clicked;
            for (size_t i = 0; i < guide.contexts.size(); ++i)
            {
                const Context& context = guide.contexts[i];
                size_t count = context.ShortcutCount();
                if (!query.Empty())
                {
                    count = 0;
                    for (const Section& section : context.sections)
                    {
                        count += static_cast<size_t>(std::count_if(section.shortcuts.begin(), section.shortcuts.end(), [&query](const Shortcut& s) { return query.Matches(s); }));
                    }
                }

                ImGui::PushID(static_cast<int>(i));
                const ImVec2 start = ImGui::GetCursorScreenPos();
                const ImVec2 itemSize(ImGui::GetContentRegionAvail().x, S(kRailItemHeight));
                if (ImGui::InvisibleButton("##context", itemSize))
                {
                    clicked = i;
                }
                const bool hovered = ImGui::IsItemHovered();
                const bool selected = query.Empty() && i == CurrentContext();
                if (selected && m_revealContext)
                {
                    ImGui::SetScrollHereY(0.5f);
                    m_revealContext = false;
                }
                ImGui::PopID();

                const ImVec2 end(start.x + itemSize.x, start.y + itemSize.y);
                if (selected || hovered)
                {
                    draw->AddRectFilled(start, end, ToU32(selected ? palette.accentFill : palette.bgRaised), S(2.0f));
                }
                if (selected)
                {
                    draw->AddRect(start, end, ToU32(palette.accentEdge), S(2.0f), 0, S(1.0f));
                }
                const float textY = start.y + (itemSize.y - ImGui::GetFontSize()) * 0.5f;
                const std::string number = std::to_string(count);
                const float numberWidth = count > 0 ? ImGui::CalcTextSize(number.c_str()).x : 0.0f;
                const std::string name = Ellipsize(context.name, itemSize.x - S(30.0f) - numberWidth);
                draw->AddText(ImVec2(start.x + S(10.0f), textY), ToU32(selected ? palette.onAccent : count > 0 ? palette.fgHot : palette.fgMid), name.c_str());
                if (count > 0)
                {
                    draw->AddText(ImVec2(end.x - S(10.0f) - numberWidth, textY), ToU32(selected ? palette.onAccent : palette.fgMid), number.c_str());
                }
            }

            ImGui::EndChild();
            ImGui::PopStyleVar(2);
            if (clicked)
            {
                SelectContext(*clicked);
            }
        }

        void GuideWindow::DrawShortcuts(const Guide& guide, const SearchQuery& query)
        {
            const auto& palette = GetOverseerPalette();
            std::vector<LayoutItem> items;
            const size_t selected = std::min(CurrentContext(), guide.contexts.size() - 1);

            if (!query.Empty())
            {
                size_t matches = 0;
                const auto addContext = [&](const Context& context) {
                    bool headingAdded = guide.contexts.size() < 2;
                    for (const Section& section : context.sections)
                    {
                        for (const Shortcut& shortcut : section.shortcuts)
                        {
                            if (!query.Matches(shortcut))
                            {
                                continue;
                            }
                            if (!headingAdded)
                            {
                                items.push_back({ .heading = context.name.c_str() });
                                headingAdded = true;
                            }
                            items.push_back({ .shortcut = &shortcut });
                            ++matches;
                        }
                    }
                };
                // The context the user was looking at comes first.
                addContext(guide.contexts[selected]);
                for (size_t i = 0; i < guide.contexts.size(); ++i)
                {
                    if (i != selected)
                    {
                        addContext(guide.contexts[i]);
                    }
                }

                ImGui::PushStyleColor(ImGuiCol_Text, palette.fgMid);
                if (matches == 0)
                {
                    ImGui::TextWrapped("Nothing matches \"%s\". Try part of a name, or keys such as \"alt f\".", m_search.data());
                }
                else
                {
                    ImGui::Text("%zu %s%s", matches, matches == 1 ? "match" : "matches", guide.contexts.size() > 1 ? " in all contexts" : "");
                }
                ImGui::PopStyleColor();
            }
            else
            {
                const Context& context = guide.contexts[selected];
                if (!context.when.empty())
                {
                    ImGui::PushStyleColor(ImGuiCol_Text, palette.fgMid);
                    ImGui::TextWrapped("%s", context.when.c_str());
                    ImGui::PopStyleColor();
                }

                bool essentials = false;
                if (context.ShortcutCount() > kEssentialsMinShortcuts)
                {
                    for (const Section& section : context.sections)
                    {
                        for (const Shortcut& shortcut : section.shortcuts)
                        {
                            if (shortcut.essential)
                            {
                                if (!essentials)
                                {
                                    items.push_back({ .heading = "Essentials" });
                                    essentials = true;
                                }
                                items.push_back({ .shortcut = &shortcut });
                            }
                        }
                    }
                }
                for (const Section& section : context.sections)
                {
                    bool headingAdded = !essentials && context.sections.size() == 1;
                    for (const Shortcut& shortcut : section.shortcuts)
                    {
                        if (essentials && shortcut.essential)
                        {
                            continue;
                        }
                        if (!headingAdded)
                        {
                            items.push_back({ .heading = section.name.empty() ? "More" : section.name.c_str() });
                            headingAdded = true;
                        }
                        items.push_back({ .shortcut = &shortcut });
                    }
                }
            }
            DrawColumns(items, query);
        }

        void GuideWindow::DrawPrompt()
        {
            const auto& palette = GetOverseerPalette();
            const float width = std::min(ImGui::GetContentRegionAvail().x, S(760.0f));
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);

            std::string title;
            std::string text;
            if (m_appGuide.guide)
            {
                title = "Update the shortcuts for " + m_appTitle;
                text = "Copy this prompt into an AI model that can read files on this PC, such as Claude Code or Codex. Its result replaces the shortcuts the guide shows now.";
            }
            else if (!m_appGuide.userFileError.empty())
            {
                title = "The shortcut file for " + m_appTitle + " can't be used";
                text = m_appGuide.userFileError + " Tell the model what is wrong, or start again with this prompt.";
            }
            else if (m_appGuide.modelFailed)
            {
                title = "The model couldn't find shortcuts for " + m_appTitle;
                text = m_appGuide.failedAttempts.empty() ?
                           "It did not say what it tried. Try another model with this prompt." :
                           "This is what it tried. The retry prompt includes this list, so the next model can start from here.";
            }
            else
            {
                title = "No shortcuts for " + m_appTitle + " yet";
                text = "Copy this prompt into an AI model that can read files on this PC, such as Claude Code or Codex. The guide shows the shortcuts when the model saves its result.";
            }

            ImGui::PushFont(m_fonts.Display(), kTitleSize);
            ImGui::PushStyleColor(ImGuiCol_Text, palette.fgPrimary);
            ImGui::TextUnformatted(title.c_str());
            ImGui::PopStyleColor();
            ImGui::PopFont();
            ImGui::TextUnformatted(text.c_str());
            ImGui::Dummy(ImVec2(0.0f, S(2.0f)));

            const bool showAttempts = !m_appGuide.guide && m_appGuide.modelFailed && !m_appGuide.failedAttempts.empty();
            if (showAttempts && ImGui::BeginTable("##attempts", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_BordersOuterH, ImVec2(width, 0.0f)))
            {
                ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(S(4.0f), S(7.0f)));
                ImGui::TableSetupColumn("Looked");
                ImGui::TableSetupColumn("Result");
                for (const Attempt& attempt : m_appGuide.failedAttempts)
                {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextWrapped("%s", attempt.looked.c_str());
                    ImGui::TableNextColumn();
                    ImGui::PushStyleColor(ImGuiCol_Text, palette.fgMid);
                    ImGui::TextWrapped("%s", attempt.result.c_str());
                    ImGui::PopStyleColor();
                }
                ImGui::PopStyleVar();
                ImGui::EndTable();
                ImGui::Dummy(ImVec2(0.0f, S(2.0f)));
            }

            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(14.0f), S(10.0f)));
            ImGui::PushStyleColor(ImGuiCol_Button, palette.accentFill);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, palette.accentHover);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, palette.accentHover);
            ImGui::PushStyleColor(ImGuiCol_Border, palette.accentEdge);
            ImGui::PushStyleColor(ImGuiCol_Text, palette.onAccent);
            const bool copy = ImGui::Button(m_appGuide.modelFailed ? "Copy retry prompt" : "Copy prompt");
            ImGui::PopStyleColor(5);
            ImGui::SameLine();
            const bool import = ImGui::Button("Import from clipboard");
            bool back = false;
            if (m_appGuide.guide)
            {
                ImGui::SameLine();
                back = ImGui::Button("Back");
            }
            ImGui::PopStyleVar();

            if (!m_statusText.empty())
            {
                ImGui::PushStyleColor(ImGuiCol_Text, m_statusIsError ? palette.stateError : palette.fgPrimary);
                ImGui::TextUnformatted(m_statusText.c_str());
                ImGui::PopStyleColor();
            }
            ImGui::PushStyleColor(ImGuiCol_Text, palette.fgMid);
            ImGui::TextUnformatted("Using a chat-only model? Copy its whole reply, then import it here.");
            ImGui::PopStyleColor();
            ImGui::PopTextWrapPos();

            // The user can read what they are about to paste.
            const float previewHeight = std::max(S(140.0f), ImGui::GetContentRegionAvail().y - S(4.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(12.0f), S(10.0f)));
            ImGui::BeginChild("##preview", ImVec2(width, previewHeight), ImGuiChildFlags_Borders);
            ImGui::PushStyleColor(ImGuiCol_Text, palette.fgMid);
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(m_promptText.c_str(), m_promptText.c_str() + m_promptText.size());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
            ImGui::EndChild();
            ImGui::PopStyleVar();

            if (copy)
            {
                CopyPrompt();
            }
            if (import)
            {
                ImportClipboard();
            }
            if (back)
            {
                m_showPrompt = false;
                m_statusText.clear();
                m_focusSearch = true;
            }
        }

        void GuideWindow::DrawFooter(const ImVec2& pos, const ImVec2& size)
        {
            const auto& palette = GetOverseerPalette();
            ImDrawList* draw = ImGui::GetWindowDrawList();
            draw->AddLine(pos, ImVec2(pos.x + size.x, pos.y), ToU32(palette.lineDim), S(1.0f));
            const float textY = pos.y + (size.y - ImGui::GetFontSize()) * 0.5f;

            const Guide* guide = CurrentGuide();
            const bool prompt = PromptVisible();
            std::string hints;
            if (prompt)
            {
                hints = "Enter: copy prompt   Ctrl+V: import   ";
            }
            else if (guide != nullptr && guide->contexts.size() > 1)
            {
                hints = "Tab: next context   ";
            }
            if (HasApp())
            {
                hints += "Ctrl+Tab: switch guide   ";
            }
            hints += "Esc: close";
            draw->AddText(ImVec2(pos.x + S(16.0f), textY), ToU32(palette.fgMid), hints.c_str());
            const float hintsEnd = pos.x + S(16.0f) + ImGui::CalcTextSize(hints.c_str()).x;

            float right = pos.x + size.x - S(16.0f);
            if (guide != nullptr && !prompt)
            {
                const LoadedGuide& loaded = m_tab == GuideTab::App ? m_appGuide : m_windowsGuide;
                if (m_tab == GuideTab::App)
                {
                    const float width = ImGui::CalcTextSize("Update").x;
                    right -= width;
                    ImGui::SetCursorPos(ImVec2(right, pos.y + S(4.0f)));
                    if (ImGui::InvisibleButton("##update", ImVec2(width, size.y - S(8.0f))))
                    {
                        m_showPrompt = true;
                        m_statusText.clear();
                        m_scrollToTop = true;
                    }
                    const ImU32 color = ToU32(ImGui::IsItemHovered() ? palette.fgPrimary : palette.fgHot);
                    draw->AddText(ImVec2(right, textY), color, "Update");
                    draw->AddLine(ImVec2(right, textY + ImGui::GetFontSize() + S(1.0f)), ImVec2(right + width, textY + ImGui::GetFontSize() + S(1.0f)), color, S(1.0f));
                    right -= S(16.0f);
                }

                std::string note;
                bool warn = false;
                if (loaded.origin == GuideOrigin::Bundled)
                {
                    note = "Bundled defaults";
                }
                else if (!guide->appVersion.empty() && !m_appVersion.empty() && !IsSameVersion(guide->appVersion, m_appVersion) && m_tab == GuideTab::App)
                {
                    note = "Made for version " + guide->appVersion;
                    warn = true;
                }
                else
                {
                    note = guide->status == GuideStatus::Partial ? "Made by a model, incomplete" : "Made by a model";
                }
                note = Ellipsize(note, right - hintsEnd - S(24.0f));
                const float width = ImGui::CalcTextSize(note.c_str()).x;
                draw->AddText(ImVec2(right - width, textY), ToU32(warn ? palette.stateWarn : palette.fgMid), note.c_str());
                if (!guide->sources.empty() && ImGui::IsMouseHoveringRect(ImVec2(right - width, pos.y), ImVec2(right, pos.y + size.y)))
                {
                    std::string sources = "Sources";
                    for (size_t i = 0; i < std::min<size_t>(guide->sources.size(), 12); ++i)
                    {
                        sources += "\n" + guide->sources[i];
                    }
                    ImGui::SetTooltip("%s", sources.c_str());
                }
                right -= width;
            }
            m_dragAreas.push_back({ static_cast<LONG>(pos.x), static_cast<LONG>(pos.y), static_cast<LONG>(hintsEnd), static_cast<LONG>(pos.y + size.y) });
        }

        void GuideWindow::DrawUi()
        {
            m_dragAreas.clear();
            const ImVec2 size = ImGui::GetIO().DisplaySize;
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(size);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            ImGui::PushFont(m_fonts.Body(), SettingsGui::AppFonts::kBodyBaseSize);
            ImGui::Begin(
                "##guide",
                nullptr,
                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                    ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
            ImGui::PopStyleVar();

            DrawHeader(size);

            const float top = S(kHeaderHeight) + S(1.0f);
            const float bodyHeight = size.y - top - S(kFooterHeight);
            const SearchQuery query(m_search.data());
            const Guide* guide = PromptVisible() ? nullptr : CurrentGuide();

            float bodyX = 0.0f;
            if (guide != nullptr && guide->contexts.size() > 1)
            {
                DrawRail(*guide, query, ImVec2(0.0f, top), ImVec2(S(kRailWidth), bodyHeight));
                bodyX = S(kRailWidth) + S(1.0f);
            }

            ImGui::SetCursorPos(ImVec2(bodyX, top));
            ImGui::PushStyleColor(ImGuiCol_ChildBg, GetOverseerPalette().bgVoid);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(kBodyPaddingX), S(kBodyPaddingY)));
            // Always reserve room for the scroll bar, so text does not reflow. Hide the bar when everything fits.
            for (const ImGuiCol color : { ImGuiCol_ScrollbarGrab, ImGuiCol_ScrollbarGrabHovered, ImGuiCol_ScrollbarGrabActive })
            {
                ImGui::PushStyleColor(color, m_bodyScrolls ? ImGui::GetStyleColorVec4(color) : ImVec4());
            }
            ImGui::BeginChild("##body", ImVec2(size.x - bodyX, bodyHeight), ImGuiChildFlags_AlwaysUseWindowPadding, guide != nullptr ? ImGuiWindowFlags_AlwaysVerticalScrollbar : 0);
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(3);
            m_bodyScrolls = ImGui::GetScrollMaxY() > 0.0f;
            if (std::exchange(m_scrollToTop, false))
            {
                ImGui::SetScrollY(0.0f);
            }
            else if (const float pages = std::exchange(m_pendingScroll, 0.0f); pages != 0.0f)
            {
                ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() + pages * bodyHeight, 0.0f, ImGui::GetScrollMaxY()));
            }
            if (guide != nullptr)
            {
                DrawShortcuts(*guide, query);
            }
            else if (PromptVisible())
            {
                DrawPrompt();
            }
            else
            {
                ImGui::TextWrapped("The Windows shortcut file is missing. Reinstall PowerToys to restore it.");
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();

            DrawFooter(ImVec2(0.0f, size.y - S(kFooterHeight)), ImVec2(size.x, S(kFooterHeight)));
            ImGui::End();
            ImGui::PopFont();
        }

        // ---- Window ----

        void GuideWindow::Close(const wchar_t* reason)
        {
            if (m_closeReason.empty())
            {
                m_closeReason = reason;
            }
        }

        bool GuideWindow::HandleKey(WPARAM key, bool ctrl, bool shift)
        {
            switch (key)
            {
            case VK_ESCAPE:
                if (m_search[0] != '\0' || HasPendingText())
                {
                    // Drop letters that were typed before Esc but not handled yet.
                    ImGui::GetIO().ClearEventsQueue();
                    ImGui::GetIO().ClearInputKeys();
                    ClearSearch();
                }
                else if (m_showPrompt)
                {
                    m_showPrompt = false;
                    m_focusSearch = true;
                }
                else
                {
                    Close(L"ESC_PRESSED");
                }
                return true;
            case VK_TAB:
                if (ctrl)
                {
                    SwitchTab(m_tab == GuideTab::App ? GuideTab::Windows : GuideTab::App);
                }
                else
                {
                    StepContext(shift ? -1 : 1);
                }
                return true;
            case VK_UP:
                m_pendingScroll -= 0.12f;
                return true;
            case VK_DOWN:
                m_pendingScroll += 0.12f;
                return true;
            case VK_PRIOR:
                m_pendingScroll -= 0.9f;
                return true;
            case VK_NEXT:
                m_pendingScroll += 0.9f;
                return true;
            case VK_RETURN:
                if (PromptVisible())
                {
                    CopyPrompt();
                    return true;
                }
                return false;
            case 'V':
                if (ctrl && PromptVisible())
                {
                    ImportClipboard();
                    return true;
                }
                return false;
            case 'P':
                if (ctrl)
                {
                    m_pinned = !m_pinned;
                    return true;
                }
                return false;
            default:
                return false;
            }
        }

        LRESULT GuideWindow::HitTest(POINT screenPoint) const
        {
            RECT client{};
            GetClientRect(m_hwnd, &client);
            POINT point = screenPoint;
            ScreenToClient(m_hwnd, &point);

            const LONG border = static_cast<LONG>(S(kResizeBorder));
            const bool left = point.x < border;
            const bool right = point.x >= client.right - border;
            const bool top = point.y < border;
            const bool bottom = point.y >= client.bottom - border;
            if (top)
            {
                return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
            }
            if (bottom)
            {
                return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
            }
            if (left || right)
            {
                return left ? HTLEFT : HTRIGHT;
            }
            for (const RECT& area : m_dragAreas)
            {
                if (PtInRect(&area, point))
                {
                    return HTCAPTION;
                }
            }
            return HTCLIENT;
        }

        LRESULT CALLBACK GuideWindow::WndProcThunk(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            if (msg == WM_NCCREATE)
            {
                const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
                auto* created = static_cast<GuideWindow*>(create->lpCreateParams);
                created->m_hwnd = hwnd;
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(created));
            }
            auto* self = reinterpret_cast<GuideWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            return self != nullptr ? self->WndProc(hwnd, msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        LRESULT GuideWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            if (SettingsGui::Theme::OnWindowMessage(hwnd, msg, wParam) && m_imguiReady)
            {
                SettingsGui::Theme::ApplyOverseerStyle(m_scale);
            }
            // These run before ImGui, so Tab and the arrows never reach the search box.
            if (m_imguiReady)
            {
                if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN)
                {
                    const bool repeat = (lParam & (1 << 30)) != 0;
                    if (!repeat)
                    {
                        m_ignoreRepeatedChars = false;
                    }
                    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
                    if (!alt && !IsWinKeyDown() && HandleKey(wParam, ctrl, shift))
                    {
                        return 0;
                    }
                }
                else if (msg == WM_CHAR && (m_ignoreRepeatedChars || IsWinKeyDown()))
                {
                    return 0;
                }
                if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam))
                {
                    return 1;
                }
            }

            switch (msg)
            {
            case WM_NCCALCSIZE:
                if (wParam == TRUE)
                {
                    return 0; // The client area covers the frame. HitTest supplies the borders.
                }
                break;
            case WM_NCHITTEST:
                return HitTest({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
            case WM_ERASEBKGND:
                return 1;
            case WM_GETMINMAXINFO:
            {
                auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
                info->ptMinTrackSize = { static_cast<LONG>(S(kMinWindowWidth)), static_cast<LONG>(S(kMinWindowHeight)) };
                return 0;
            }
            case WM_SIZE:
                if (wParam != SIZE_MINIMIZED && m_swapChain && LOWORD(lParam) > 0 && HIWORD(lParam) > 0)
                {
                    m_renderTarget.Reset();
                    m_swapChain->ResizeBuffers(0, LOWORD(lParam), HIWORD(lParam), DXGI_FORMAT_UNKNOWN, 0);
                    CreateRenderTarget();
                    RenderFrame(); // Keeps drawing while the user drags an edge.
                }
                return 0;
            case WM_DPICHANGED:
            {
                m_scale = static_cast<float>(HIWORD(wParam)) / 96.0f;
                SettingsGui::Theme::ApplyOverseerStyle(m_scale);
                const auto* suggested = reinterpret_cast<const RECT*>(lParam);
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left, suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
                return 0;
            }
            case WM_ACTIVATE:
                if (LOWORD(wParam) == WA_INACTIVE && !m_pinned && IsWindowVisible(hwnd))
                {
                    Close(L"FOCUS_LOST");
                }
                break;
            case WM_CLOSE:
                Close(L"WINDOW_CLOSED");
                return 0;
            default:
                break;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        bool GuideWindow::InitDevice()
        {
            DXGI_SWAP_CHAIN_DESC desc{};
            desc.BufferCount = 2;
            desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.OutputWindow = m_hwnd;
            desc.SampleDesc.Count = 1;
            desc.Windowed = TRUE;
            desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

            const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
            HRESULT hr = E_FAIL;
            // Starting the graphics driver takes most of the time to open the guide. This window rarely redraws, so the
            // software renderer is faster overall.
            for (const D3D_DRIVER_TYPE driver : { D3D_DRIVER_TYPE_WARP, D3D_DRIVER_TYPE_HARDWARE })
            {
                hr = D3D11CreateDeviceAndSwapChain(
                    nullptr, driver, nullptr, 0, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &desc, &m_swapChain, &m_device, nullptr, &m_context);
                if (SUCCEEDED(hr))
                {
                    break;
                }
            }
            if (FAILED(hr))
            {
                Logger::error("Failed to create the Direct3D device. HRESULT {:#x}", static_cast<unsigned int>(hr));
                return false;
            }
            CreateRenderTarget();
            return m_renderTarget != nullptr;
        }

        void GuideWindow::CreateRenderTarget()
        {
            Microsoft::WRL::ComPtr<ID3D11Texture2D> buffer;
            if (SUCCEEDED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&buffer))))
            {
                m_device->CreateRenderTargetView(buffer.Get(), nullptr, &m_renderTarget);
            }
        }

        void GuideWindow::RenderFrame()
        {
            if (m_rendering || !m_imguiReady || !m_renderTarget)
            {
                return;
            }
            m_rendering = true;
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();
            DrawUi();
            ImGui::Render();

            const auto& background = GetOverseerPalette().bgVoid;
            const float clear[4] = { background.x, background.y, background.z, 1.0f };
            m_context->OMSetRenderTargets(1, m_renderTarget.GetAddressOf(), nullptr);
            m_context->ClearRenderTargetView(m_renderTarget.Get(), clear);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            m_swapChain->Present(1, 0);
            m_rendering = false;
        }

        bool GuideWindow::Create()
        {
            m_windowsGuide = m_store.LoadWindows();
            if (m_windowsGuide.guide)
            {
                m_windowsContext = RestoreContext(*m_windowsGuide.guide, kWindowsStem);
            }
            if (HasApp())
            {
                m_exeName = WideToUtf8(m_options.app->exeName);
                m_appVersion = WideToUtf8(m_options.app->version);
                m_tab = GuideTab::App;
                ReloadAppGuide();
            }

            WNDCLASSEXW windowClass{ sizeof(windowClass) };
            windowClass.lpfnWndProc = WndProcThunk;
            windowClass.hInstance = m_options.instance;
            windowClass.hIcon = LoadIconW(m_options.instance, MAKEINTRESOURCEW(IDI_SHORTCUT_GUIDE));
            windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            windowClass.lpszClassName = kWindowClassName;
            RegisterClassExW(&windowClass);

            // Open in the middle of the monitor the user is working on.
            MONITORINFO monitor{ sizeof(monitor) };
            GetMonitorInfoW(MonitorFromWindow(m_options.foregroundWindow, MONITOR_DEFAULTTOPRIMARY), &monitor);
            const RECT work = monitor.rcWork;
            if (CreateWindowExW(
                    WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kWindowClassName, kWindowTitle, WS_POPUP | WS_THICKFRAME | WS_CLIPCHILDREN,
                    work.left, work.top, 100, 100, nullptr, nullptr, m_options.instance, this) == nullptr)
            {
                Logger::error("Failed to create the guide window. Error {}", GetLastError());
                return false;
            }
            m_scale = static_cast<float>(GetDpiForWindow(m_hwnd)) / 96.0f;
            const int workWidth = work.right - work.left;
            const int workHeight = work.bottom - work.top;
            const int width = std::min(static_cast<int>(S(kWindowWidth)), workWidth * 95 / 100);
            const int height = std::min(static_cast<int>(S(kWindowHeight)), workHeight * 95 / 100);
            SetWindowPos(
                m_hwnd, HWND_TOPMOST, work.left + (workWidth - width) / 2, work.top + (workHeight - height) / 2, width, height, SWP_NOACTIVATE | SWP_FRAMECHANGED);
            SettingsGui::Theme::ApplyOverseerWindowChrome(m_hwnd);

            if (!InitDevice())
            {
                return false;
            }
            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.LogFilename = nullptr;
            io.ConfigInputTextCursorBlink = false; // A pinned guide then draws nothing while it is idle.
            ImGui_ImplWin32_Init(m_hwnd);
            ImGui_ImplDX11_Init(m_device.Get(), m_context.Get());
            m_fonts.LoadEmbeddedFonts(m_options.instance);
            SettingsGui::Theme::ApplyOverseerStyle(m_scale);
            m_imguiReady = true;
            return true;
        }

        void GuideWindow::Poll()
        {
            const ULONGLONG now = GetTickCount64();

            // Activation normally closes the guide. This also covers a click when Windows refused to give it focus.
            const bool mouseDown = IsMouseButtonDown();
            if (mouseDown && !m_mouseWasDown && !m_pinned)
            {
                POINT cursor{};
                RECT window{};
                if (GetCursorPos(&cursor) && GetWindowRect(m_hwnd, &window) && !PtInRect(&window, cursor))
                {
                    Close(L"MOUSE_BUTTONUP");
                }
            }
            m_mouseWasDown = mouseDown;

            if (m_closeOnWinRelease && !m_pinned && !IsWinKeyDown())
            {
                Close(L"WIN_RELEASED");
            }

            if (HasApp() && now >= m_nextFileCheck)
            {
                m_nextFileCheck = now + kFileCheckMs;
                if (const auto time = m_store.UserFileTime(m_exeName); time && time != m_appGuide.userFileTime)
                {
                    m_showPrompt = false;
                    m_statusText.clear();
                    ReloadAppGuide();
                    m_activeFrames = kActiveBurstFrames;
                }
            }
        }

        std::wstring GuideWindow::Run()
        {
            m_mouseWasDown = IsMouseButtonDown();
            if (m_options.openedByHoldingWin && IsWinKeyDown())
            {
                m_closeOnWinRelease = true;
                // Another key press while Win is held stops Start from opening when Win is released.
                INPUT keys[2]{};
                keys[0].type = keys[1].type = INPUT_KEYBOARD;
                keys[0].ki.wVk = keys[1].ki.wVk = 0xFF;
                keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(ARRAYSIZE(keys), keys, sizeof(INPUT));
            }

            RenderFrame(); // The first visible frame is already complete.
            ShowWindow(m_hwnd, SW_SHOWNA);
            // Windows lets the process that received the last input take the foreground. An empty input is enough.
            INPUT empty{ .type = INPUT_MOUSE };
            SendInput(1, &empty, sizeof(INPUT));
            SetForegroundWindow(m_hwnd);
            SetFocus(m_hwnd);

            std::vector<HANDLE> handles;
            for (const HANDLE handle : { m_options.exitEvent, m_options.runnerProcess })
            {
                if (handle != nullptr)
                {
                    handles.push_back(handle);
                }
            }

            auto lastFrame = std::chrono::steady_clock::now();
            const auto untilNextFrame = [&lastFrame] {
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - lastFrame).count();
                return elapsed < kMinFrameMs ? kMinFrameMs - static_cast<DWORD>(elapsed) : 0;
            };
            while (m_closeReason.empty())
            {
                const DWORD count = static_cast<DWORD>(handles.size());
                const DWORD wait = MsgWaitForMultipleObjects(count, handles.data(), FALSE, m_activeFrames > 0 ? untilNextFrame() : kPollMs, QS_ALLINPUT);
                if (wait < WAIT_OBJECT_0 + count)
                {
                    Close(handles[wait - WAIT_OBJECT_0] == m_options.exitEvent ? L"THE_SHORTCUT_PRESSED" : L"RUNNER_EXITED");
                    break;
                }

                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
                {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                    m_activeFrames = kActiveBurstFrames;
                }
                Poll();
                if (m_closeReason.empty() && m_activeFrames > 0 && untilNextFrame() == 0)
                {
                    --m_activeFrames;
                    lastFrame = std::chrono::steady_clock::now();
                    RenderFrame();
                    // ImGui spreads quick input over several frames. Draw until it has handled all of it.
                    if (!ImGui::GetCurrentContext()->InputEventsQueue.empty())
                    {
                        m_activeFrames = kActiveBurstFrames;
                    }
                }
            }
            return m_closeReason;
        }

        void GuideWindow::Destroy()
        {
            if (m_hwnd != nullptr)
            {
                ShowWindow(m_hwnd, SW_HIDE);
            }
            m_store.SaveState();
            if (m_imguiReady)
            {
                m_imguiReady = false;
                ImGui_ImplDX11_Shutdown();
                ImGui_ImplWin32_Shutdown();
                ImGui::DestroyContext();
            }
            if (m_hwnd != nullptr)
            {
                SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, 0);
                DestroyWindow(std::exchange(m_hwnd, nullptr));
            }
        }
    }

    std::wstring RunGuideWindow(const GuideWindowOptions& options, GuideStore& store)
    {
        GuideWindow window(options, store);
        std::wstring reason = L"FAILED";
        if (window.Create())
        {
            reason = window.Run();
        }
        window.Destroy();
        return reason;
    }
}
