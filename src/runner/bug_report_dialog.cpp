#include "pch.h"
#include "bug_report_dialog.h"
#include "Generated files/resource.h"

#include <common/Themes/overseer_gdi.h>
#include <common/utils/resources.h>
#include <common/version/version.h>

#include <commctrl.h>
#include <ShlObj.h>
#include <shellapi.h>

#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>

namespace
{
    constexpr UINT WM_BUGREPORT_DONE = WM_APP + 1;
    constexpr UINT WM_BUGREPORT_FAILED = WM_APP + 2;

    constexpr int ID_BTN_OPEN_FOLDER = 1001;
    constexpr int ID_BTN_CREATE_ISSUE = 1002;
    constexpr int ID_BTN_CLOSE = 1003;
    constexpr UINT_PTR ANIM_TIMER_ID = 1;

    const wchar_t* kWindowClass = L"PowerToysBugReportDialog";

    // Only one bug report dialog can be open at a time.
    std::atomic<HWND> g_dialogWnd{ nullptr };

    struct DialogState
    {
        UINT dpi = 96;
        HWND hStatus = nullptr; // header text (generating / done / failed)
        HWND hPath = nullptr; // read-only edit showing the .zip path
        HWND hHint = nullptr; // secondary explanatory text
        HWND hOpenFolder = nullptr;
        HWND hCreateIssue = nullptr;
        HWND hClose = nullptr;
        HFONT hFont = nullptr;
        HFONT hHeaderFont = nullptr;
        wil::unique_hbrush background;
        wil::unique_hbrush panel;
        HWND hotButton = nullptr;
        bool failed = false;
        std::wstring zipPath;
        int animDots = 0;
        bool done = false;
    };

    int Scale(int value, UINT dpi)
    {
        return MulDiv(value, static_cast<int>(dpi), 96);
    }

    void UpdateBrushes(DialogState* st)
    {
        st->background.reset(CreateSolidBrush(Overseer::ToColorRef(Overseer::Current().bgVoid)));
        st->panel.reset(CreateSolidBrush(Overseer::ToColorRef(Overseer::Current().bgPanel)));
    }

    void ShowCtl(HWND ctl, bool show)
    {
        ShowWindow(ctl, show ? SW_SHOW : SW_HIDE);
    }

    std::wstring GetDesktopPath()
    {
        PWSTR raw = nullptr;
        std::wstring result;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, KF_FLAG_DEFAULT, nullptr, &raw)))
        {
            result = raw;
        }
        if (raw)
        {
            CoTaskMemFree(raw);
        }
        return result;
    }

    // The tool names its output PowerToysReport_<timestamp>.zip, so pick the most
    // recently written matching file in the destination folder.
    std::wstring FindNewestReport(const std::wstring& folder)
    {
        namespace fs = std::filesystem;
        if (folder.empty())
        {
            return {};
        }

        std::wstring best;
        fs::file_time_type bestTime{};
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(folder, ec))
        {
            if (ec)
            {
                break;
            }
            std::error_code itemEc;
            if (!entry.is_regular_file(itemEc))
            {
                continue;
            }
            const auto name = entry.path().filename().wstring();
            if (name.rfind(L"PowerToysReport_", 0) != 0 || entry.path().extension() != L".zip")
            {
                continue;
            }
            const auto writeTime = fs::last_write_time(entry, itemEc);
            if (itemEc)
            {
                continue;
            }
            if (best.empty() || writeTime > bestTime)
            {
                best = entry.path().wstring();
                bestTime = writeTime;
            }
        }
        return best;
    }

    // The dialog is created from the runner (a background process). When the
    // request comes from Settings, Settings owns the foreground, so a plain
    // SetForegroundWindow would leave the dialog hidden behind it. Use the
    // canonical AttachThreadInput recipe to reliably bring it to the front.
    void ForceForeground(HWND hwnd)
    {
        const HWND foreground = GetForegroundWindow();
        const DWORD targetThread = GetWindowThreadProcessId(hwnd, nullptr);
        const DWORD foregroundThread = foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
        const bool attach = foregroundThread != 0 && foregroundThread != targetThread;
        if (attach)
        {
            AttachThreadInput(foregroundThread, targetThread, TRUE);
        }
        BringWindowToTop(hwnd);
        SetForegroundWindow(hwnd);
        SetActiveWindow(hwnd);
        if (attach)
        {
            AttachThreadInput(foregroundThread, targetThread, FALSE);
        }
    }

    void RevealZip(const std::wstring& path)
    {
        if (path.empty())
        {
            return;
        }
        const std::wstring args = L"/select,\"" + path + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
    }

    void OpenIssuePage(const std::wstring& zipPath)
    {
        const std::wstring url =
            L"https://github.com/microsoft/PowerToys/issues/new?template=bug_report.yml&labels=Issue-Bug%2CTriage-Needed&version=" +
            get_product_version();
        ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);

        // Reveal the .zip so the user can drag it into the freshly opened issue page.
        RevealZip(zipPath);
    }

    LRESULT CALLBACK ButtonProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data)
    {
        auto* st = reinterpret_cast<DialogState*>(data);
        switch (msg)
        {
        case WM_MOUSEMOVE:
            if (st->hotButton != hwnd)
            {
                st->hotButton = hwnd;
                TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&track);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case WM_MOUSELEAVE:
            st->hotButton = nullptr;
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, ButtonProc, id);
            break;
        }
        return DefSubclassProc(hwnd, msg, wParam, lParam);
    }

    HWND CreateButton(HWND parent, int id, const std::wstring& text, DialogState* st, HINSTANCE inst, bool visible)
    {
        HWND btn = CreateWindowExW(0,
                                   L"BUTTON",
                                   text.c_str(),
                                   WS_CHILD | WS_TABSTOP | BS_OWNERDRAW | (visible ? WS_VISIBLE : 0),
                                   0,
                                   0,
                                   0,
                                   0,
                                   parent,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                   inst,
                                   nullptr);
        SendMessageW(btn, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFont), TRUE);
        SetWindowSubclass(btn, ButtonProc, 1, reinterpret_cast<DWORD_PTR>(st));
        return btn;
    }

    // Reporting on GitHub is what the window is for, so that is the yellow button.
    void DrawButton(const DRAWITEMSTRUCT& item, const DialogState* st)
    {
        const Overseer::Palette& p = Overseer::Current();
        const bool primary = item.CtlID == ID_BTN_CREATE_ISSUE;
        const bool hot = st->hotButton == item.hwndItem || (item.itemState & ODS_SELECTED) != 0;
        const bool focused = (item.itemState & ODS_FOCUS) != 0 && (item.itemState & ODS_NOFOCUSRECT) == 0;
        const uint32_t fill = primary ? (hot ? p.accentHover : p.accentFill) : (hot ? p.lineDim : p.bgRaised);
        const uint32_t edge = primary ? p.accentEdge : p.lineDim;

        FillRect(item.hDC, &item.rcItem, st->background.get());
        const wil::unique_hbrush brush(CreateSolidBrush(Overseer::ToColorRef(fill)));
        const wil::unique_hpen pen(CreatePen(PS_INSIDEFRAME, Scale(focused ? 2 : 1, st->dpi), Overseer::ToColorRef(focused ? p.fgHot : edge)));
        const HGDIOBJ oldBrush = SelectObject(item.hDC, brush.get());
        const HGDIOBJ oldPen = SelectObject(item.hDC, pen.get());
        const HGDIOBJ oldFont = SelectObject(item.hDC, st->hFont);
        const int corner = Scale(4, st->dpi);
        RoundRect(item.hDC, item.rcItem.left, item.rcItem.top, item.rcItem.right, item.rcItem.bottom, corner, corner);

        wchar_t text[128]{};
        GetWindowTextW(item.hwndItem, text, ARRAYSIZE(text));
        RECT textRect = item.rcItem;
        SetBkMode(item.hDC, TRANSPARENT);
        SetTextColor(item.hDC, Overseer::ToColorRef(primary ? p.onAccent : p.fgHot));
        DrawTextW(item.hDC, text, -1, &textRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(item.hDC, oldFont);
        SelectObject(item.hDC, oldPen);
        SelectObject(item.hDC, oldBrush);
    }

    // Shows the buttons at the right edge, with the most important one last.
    void LayoutButtons(HWND hwnd, DialogState* st, bool all)
    {
        RECT client{};
        GetClientRect(hwnd, &client);
        const int margin = Scale(20, st->dpi);
        const int height = Scale(30, st->dpi);
        int right = client.right - margin;
        const std::pair<HWND, int> buttons[] = { { st->hCreateIssue, 150 }, { st->hOpenFolder, 120 }, { st->hClose, 100 } };
        for (const auto& [button, logicalWidth] : buttons)
        {
            const bool show = all || button == st->hClose;
            if (show)
            {
                const int width = Scale(logicalWidth, st->dpi);
                SetWindowPos(button, nullptr, right - width, client.bottom - margin - height, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
                right -= width + Scale(8, st->dpi);
            }
            ShowCtl(button, show);
        }
        // While the path isn't there yet, the hint takes its place.
        SetWindowPos(st->hHint, nullptr, margin, Scale(all ? 108 : 68, st->dpi), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    // The path stands in a frame, drawn around its control.
    RECT PathFrame(HWND hwnd, const DialogState* st)
    {
        RECT frame{};
        GetWindowRect(st->hPath, &frame);
        MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&frame), 2);
        InflateRect(&frame, Scale(8, st->dpi), Scale(6, st->dpi));
        return frame;
    }

    void CreateControls(HWND hwnd, DialogState* st)
    {
        const HINSTANCE inst = reinterpret_cast<HINSTANCE>(&__ImageBase);
        const UINT dpi = st->dpi;

        RECT cr{};
        GetClientRect(hwnd, &cr);
        const int margin = Scale(20, dpi);
        const int contentW = cr.right - 2 * margin;
        int y = margin;

        st->hStatus = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, margin, y, contentW, Scale(44, dpi), hwnd, nullptr, inst, nullptr);
        SendMessageW(st->hStatus, WM_SETFONT, reinterpret_cast<WPARAM>(st->hHeaderFont), TRUE);
        y += Scale(54, dpi);

        st->hPath = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_READONLY | ES_AUTOHSCROLL | WS_TABSTOP, margin + Scale(8, dpi), y, contentW - Scale(16, dpi), Scale(20, dpi), hwnd, nullptr, inst, nullptr);
        SendMessageW(st->hPath, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFont), TRUE);
        ShowCtl(st->hPath, false);
        y += Scale(34, dpi);

        st->hHint = CreateWindowExW(0, L"STATIC", GET_RESOURCE_STRING(IDS_BUGREPORT_GENERATING_HINT).c_str(), WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, margin, y, contentW, Scale(48, dpi), hwnd, nullptr, inst, nullptr);
        SendMessageW(st->hHint, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFont), TRUE);

        st->hClose = CreateButton(hwnd, ID_BTN_CLOSE, GET_RESOURCE_STRING(IDS_BUGREPORT_CLOSE), st, inst, true);
        st->hOpenFolder = CreateButton(hwnd, ID_BTN_OPEN_FOLDER, GET_RESOURCE_STRING(IDS_BUGREPORT_OPEN_FOLDER), st, inst, false);
        st->hCreateIssue = CreateButton(hwnd, ID_BTN_CREATE_ISSUE, GET_RESOURCE_STRING(IDS_BUGREPORT_CREATE_ISSUE), st, inst, false);
        LayoutButtons(hwnd, st, false);
    }

    void SetDoneState(HWND hwnd, DialogState* st)
    {
        st->done = true;
        SetWindowTextW(st->hStatus, GET_RESOURCE_STRING(IDS_BUGREPORT_DONE_HEADER).c_str());
        SetWindowTextW(st->hPath, st->zipPath.c_str());
        SetWindowTextW(st->hHint, GET_RESOURCE_STRING(IDS_BUGREPORT_DONE_HINT).c_str());
        ShowCtl(st->hPath, true);
        LayoutButtons(hwnd, st, true);
        InvalidateRect(hwnd, nullptr, TRUE);
        SetFocus(st->hCreateIssue);
    }

    void SetFailedState(DialogState* st)
    {
        st->done = true;
        st->failed = true;
        SetWindowTextW(st->hStatus, GET_RESOURCE_STRING(IDS_BUGREPORT_FAILED).c_str());
        ShowCtl(st->hPath, false);
        ShowCtl(st->hHint, false);
        SetFocus(st->hClose);
    }

    LRESULT CALLBACK DlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        DialogState* st = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (st && Overseer::OnWindowMessage(hwnd, msg, wParam))
        {
            UpdateBrushes(st);
            RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
        }
        switch (msg)
        {
        case WM_CREATE:
        {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            st = static_cast<DialogState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
            CreateControls(hwnd, st);
            SetWindowTextW(st->hStatus, GET_RESOURCE_STRING(IDS_BUGREPORT_GENERATING).c_str());
            SetTimer(hwnd, ANIM_TIMER_ID, 400, nullptr);
            return 0;
        }
        case WM_TIMER:
            if (st && wParam == ANIM_TIMER_ID && !st->done)
            {
                st->animDots = (st->animDots + 1) % 4;
                std::wstring text = GET_RESOURCE_STRING(IDS_BUGREPORT_GENERATING);
                text.append(static_cast<size_t>(st->animDots), L'.');
                SetWindowTextW(st->hStatus, text.c_str());
            }
            return 0;
        case WM_BUGREPORT_DONE:
            if (st)
            {
                KillTimer(hwnd, ANIM_TIMER_ID);
                SetDoneState(hwnd, st);
            }
            return 0;
        case WM_BUGREPORT_FAILED:
            if (st)
            {
                KillTimer(hwnd, ANIM_TIMER_ID);
                SetFailedState(st);
            }
            return 0;
        case WM_ERASEBKGND:
            if (st)
            {
                const HDC dc = reinterpret_cast<HDC>(wParam);
                RECT client{};
                GetClientRect(hwnd, &client);
                FillRect(dc, &client, st->background.get());
                if (IsWindowVisible(st->hPath))
                {
                    const RECT frame = PathFrame(hwnd, st);
                    const wil::unique_hbrush line(CreateSolidBrush(Overseer::ToColorRef(Overseer::Current().lineDim)));
                    FillRect(dc, &frame, st->panel.get());
                    FrameRect(dc, &frame, line.get());
                }
                return 1;
            }
            break;
        case WM_CTLCOLORSTATIC:
            if (st)
            {
                const Overseer::Palette& p = Overseer::Current();
                const HWND control = reinterpret_cast<HWND>(lParam);
                const bool path = control == st->hPath;
                const uint32_t color = path ? p.fgHot : (control == st->hHint ? p.fgMid : (st->failed ? p.stateError : p.fgPrimary));
                SetBkColor(reinterpret_cast<HDC>(wParam), Overseer::ToColorRef(path ? p.bgPanel : p.bgVoid));
                SetTextColor(reinterpret_cast<HDC>(wParam), Overseer::ToColorRef(color));
                return reinterpret_cast<LRESULT>(path ? st->panel.get() : st->background.get());
            }
            break;
        case WM_DRAWITEM:
            if (st)
            {
                DrawButton(*reinterpret_cast<const DRAWITEMSTRUCT*>(lParam), st);
                return TRUE;
            }
            break;
        case WM_COMMAND:
            if (st)
            {
                int command = LOWORD(wParam);
                if (command == IDOK)
                {
                    // Enter: the button with the focus, or else the most important one.
                    const HWND focus = GetFocus();
                    const bool button = focus == st->hOpenFolder || focus == st->hCreateIssue || focus == st->hClose;
                    command = button ? GetDlgCtrlID(focus) : (st->zipPath.empty() ? 0 : ID_BTN_CREATE_ISSUE);
                }
                switch (command)
                {
                case ID_BTN_OPEN_FOLDER:
                    RevealZip(st->zipPath);
                    return 0;
                case ID_BTN_CREATE_ISSUE:
                    OpenIssuePage(st->zipPath);
                    return 0;
                case ID_BTN_CLOSE:
                case IDCANCEL: // Escape
                    DestroyWindow(hwnd);
                    return 0;
                }
            }
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    void RegisterDialogClass()
    {
        static std::once_flag flag;
        std::call_once(flag, []() {
            WNDCLASSEXW wc{ sizeof(wc) };
            wc.lpfnWndProc = DlgProc;
            wc.hInstance = reinterpret_cast<HINSTANCE>(&__ImageBase);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.hbrBackground = nullptr; // WM_ERASEBKGND
            wc.lpszClassName = kWindowClass;
            wc.hIcon = LoadIconW(reinterpret_cast<HINSTANCE>(&__ImageBase), MAKEINTRESOURCEW(APPICON));
            RegisterClassExW(&wc);
        });
    }
}

void run_bug_report_dialog(const std::wstring& toolPath, const std::function<void()>& onProcessFinished)
{
    // If a result window from a previous run is still open, just focus it
    // instead of starting a second report.
    if (HWND existing = g_dialogWnd.load())
    {
        if (IsWindow(existing))
        {
            ForceForeground(existing);
            if (onProcessFinished)
            {
                onProcessFinished();
            }
            return;
        }

        g_dialogWnd.store(nullptr);
    }

    RegisterDialogClass();

    DialogState st;
    st.dpi = GetDpiForSystem();
    Overseer::Refresh();
    UpdateBrushes(&st);
    Overseer::LoadGdiFonts(reinterpret_cast<HINSTANCE>(&__ImageBase));
    st.hFont = Overseer::CreateGdiFont(Overseer::kBodyFace, 15.0f, st.dpi);
    st.hHeaderFont = Overseer::CreateGdiFont(Overseer::kDisplayFace, 22.0f, st.dpi);

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_APPWINDOW;

    RECT rc{ 0, 0, Scale(480, st.dpi), Scale(270, st.dpi) };
    AdjustWindowRectExForDpi(&rc, style, FALSE, exStyle, st.dpi);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int x = work.left + ((work.right - work.left) - w) / 2;
    const int y = work.top + ((work.bottom - work.top) - h) / 2;

    HWND hwnd = CreateWindowExW(exStyle,
                                kWindowClass,
                                GET_RESOURCE_STRING(IDS_BUGREPORT_DIALOG_TITLE).c_str(),
                                style,
                                x,
                                y,
                                w,
                                h,
                                nullptr,
                                nullptr,
                                reinterpret_cast<HINSTANCE>(&__ImageBase),
                                &st);

    bool finishedNotified = false;
    auto notifyFinished = [&]() {
        if (!finishedNotified)
        {
            finishedNotified = true;
            if (onProcessFinished)
            {
                onProcessFinished();
            }
        }
    };

    if (!hwnd)
    {
        // Fall back to running the tool without UI so a report is still produced.
        SHELLEXECUTEINFOW sei{ sizeof(sei) };
        sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NO_CONSOLE;
        sei.lpFile = toolPath.c_str();
        sei.nShow = SW_HIDE;
        if (ShellExecuteExW(&sei) && sei.hProcess)
        {
            const wil::unique_handle process{ sei.hProcess };
            WaitForSingleObject(process.get(), INFINITE);
        }
        notifyFinished();
        if (st.hFont)
        {
            DeleteObject(st.hFont);
        }
        if (st.hHeaderFont)
        {
            DeleteObject(st.hHeaderFont);
        }
        return;
    }

    Overseer::ApplyWindowChrome(hwnd);
    g_dialogWnd.store(hwnd);
    ShowWindow(hwnd, SW_SHOW);
    ForceForeground(hwnd);

    const std::wstring desktop = GetDesktopPath();

    STARTUPINFOW si{ sizeof(si) };
    wil::unique_process_information pi;
    std::wstring cmd = L"\"" + toolPath + L"\"";
    const BOOL started = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);

    bool processHandled = !started;
    if (!started)
    {
        PostMessageW(hwnd, WM_BUGREPORT_FAILED, 0, 0);
        notifyFinished();
    }

    MSG msg;
    bool running = true;
    while (running)
    {
        const DWORD count = processHandled ? 0 : 1;
        HANDLE handles[1] = { pi.hProcess };
        const DWORD result = MsgWaitForMultipleObjects(count, count ? handles : nullptr, FALSE, INFINITE, QS_ALLINPUT);

        if (count == 1 && result == WAIT_OBJECT_0)
        {
            DWORD exitCode = 1;
            GetExitCodeProcess(pi.hProcess, &exitCode);
            processHandled = true;
            pi.reset();

            const std::wstring zip = (exitCode == 0) ? FindNewestReport(desktop) : std::wstring{};
            if (exitCode == 0 && !zip.empty())
            {
                st.zipPath = zip;
                PostMessageW(hwnd, WM_BUGREPORT_DONE, 0, 0);
            }
            else
            {
                PostMessageW(hwnd, WM_BUGREPORT_FAILED, 0, 0);
            }
            notifyFinished();
            continue;
        }

        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                running = false;
                break;
            }
            if (!IsDialogMessageW(hwnd, &msg))
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }

    g_dialogWnd.store(nullptr);

    // If the window was closed before the tool finished, keep waiting for the tool
    // so we only clear the "running" state once the process actually exits.
    if (pi.hProcess)
    {
        WaitForSingleObject(pi.hProcess, INFINITE);
    }
    pi.reset();
    notifyFinished();
    if (st.hFont)
    {
        DeleteObject(st.hFont);
    }
    if (st.hHeaderFont)
    {
        DeleteObject(st.hHeaderFont);
    }
}
