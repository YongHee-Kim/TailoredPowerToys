#include "pch.h"

#include "Tray.h"

#include "Constants.h"

namespace mwbrt
{
    namespace
    {
        constexpr UINT kTrayId = 1;

        NOTIFYICONDATAW BaseData(HWND owner) noexcept
        {
            NOTIFYICONDATAW nid{};
            nid.cbSize = sizeof(nid);
            nid.hWnd = owner;
            nid.uID = kTrayId;
            return nid;
        }

        template<size_t N>
        void CopyTruncated(wchar_t (&dst)[N], const std::wstring& src) noexcept
        {
            wcsncpy_s(dst, N, src.c_str(), _TRUNCATE);
        }
    }

    Tray::~Tray()
    {
        Destroy();
    }

    bool Tray::Create(HWND owner, UINT callbackMessage, HICON icon)
    {
        m_owner = owner;
        m_message = callbackMessage;
        m_icon = icon;
        if (m_tooltip.empty())
        {
            m_tooltip = kAppTitle;
        }
        return Add();
    }

    bool Tray::Add()
    {
        auto nid = BaseData(m_owner);
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        nid.uCallbackMessage = m_message;
        nid.hIcon = m_icon;
        CopyTruncated(nid.szTip, m_tooltip);
        m_added = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
        if (m_added)
        {
            nid.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &nid);
        }
        return m_added;
    }

    void Tray::Recreate()
    {
        if (m_owner != nullptr)
        {
            m_added = false;
            Add();
        }
    }

    void Tray::Destroy() noexcept
    {
        if (m_added)
        {
            auto nid = BaseData(m_owner);
            Shell_NotifyIconW(NIM_DELETE, &nid);
            m_added = false;
        }
    }

    void Tray::SetTooltip(const std::wstring& text)
    {
        if (text == m_tooltip)
        {
            return;
        }
        m_tooltip = text;
        if (!m_added)
        {
            return;
        }
        auto nid = BaseData(m_owner);
        nid.uFlags = NIF_TIP | NIF_SHOWTIP;
        CopyTruncated(nid.szTip, m_tooltip);
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }

    void Tray::ShowBalloon(const std::wstring& title, const std::wstring& text)
    {
        if (!m_added)
        {
            return;
        }
        auto nid = BaseData(m_owner);
        nid.uFlags = NIF_INFO;
        nid.dwInfoFlags = NIIF_INFO | NIIF_RESPECT_QUIET_TIME;
        CopyTruncated(nid.szInfoTitle, title);
        CopyTruncated(nid.szInfo, text);
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }

    UINT Tray::ShowMenu(const TrayMenuState& state)
    {
        wil::unique_hmenu menu(CreatePopupMenu());
        wil::unique_hmenu machines(CreatePopupMenu());
        if (!menu || !machines)
        {
            return 0;
        }
        UINT id = kCmdMachineBase;
        if (state.machines.empty())
        {
            AppendMenuW(machines.get(), MF_STRING | MF_GRAYED, id, L"(none)");
        }
        for (const auto& m : state.machines)
        {
            const std::wstring label = m.name + L"\t" + m.status;
            AppendMenuW(machines.get(), MF_STRING | MF_GRAYED, id++, label.c_str());
        }
        AppendMenuW(menu.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(machines.get()), L"Connected machines");
        machines.release(); // owned by `menu`
        AppendMenuW(menu.get(), MF_STRING, kCmdPair, L"Pair / Setup…");
        AppendMenuW(menu.get(), MF_STRING, kCmdReconnect, L"Reconnect");
        AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu.get(), MF_STRING | (state.switchAll ? MF_CHECKED : 0u), kCmdSwitchAll, L"Switch to all PCs");
        AppendMenuW(menu.get(), MF_STRING | (state.easyMouse ? MF_CHECKED : 0u) | (state.easyMouseToggleable ? 0u : MF_GRAYED), kCmdEasyMouse, L"Easy Mouse");
        AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu.get(), MF_STRING, kCmdOpenSettings, L"Open settings file");
        if (state.showExit)
        {
            AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu.get(), MF_STRING, kCmdExit, L"Exit");
        }

        POINT pt{};
        GetCursorPos(&pt);
        SetForegroundWindow(m_owner);
        const UINT cmd = static_cast<UINT>(TrackPopupMenuEx(menu.get(), TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, m_owner, nullptr));
        PostMessageW(m_owner, WM_NULL, 0, 0);
        return cmd;
    }
}
