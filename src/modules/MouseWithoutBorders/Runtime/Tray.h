#pragma once

// Notification-area icon (NOTIFYICON_VERSION_4) with tooltip, balloons and the context menu.

#include <windows.h>

#include <string>
#include <vector>

namespace mwbrt
{
    enum TrayCommand : UINT
    {
        kCmdPair = 1001,
        kCmdReconnect = 1002,
        kCmdSwitchAll = 1003,
        kCmdEasyMouse = 1004,
        kCmdOpenSettings = 1005,
        kCmdExit = 1006,
        kCmdMachineBase = 1100, // read-only entries
    };

    struct TrayMenuState
    {
        struct Machine
        {
            std::wstring name;
            std::wstring status;
        };
        std::vector<Machine> machines;
        bool switchAll = false;
        bool easyMouse = false;
        bool easyMouseToggleable = true;
        bool showExit = false;
    };

    class Tray
    {
    public:
        Tray() = default;
        ~Tray();
        Tray(const Tray&) = delete;
        Tray& operator=(const Tray&) = delete;

        bool Create(HWND owner, UINT callbackMessage, HICON icon);
        void Recreate(); // after TaskbarCreated
        void Destroy() noexcept;
        void SetTooltip(const std::wstring& text);
        void ShowBalloon(const std::wstring& title, const std::wstring& text);
        // Shows the context menu at the cursor; returns the chosen command (0 = none).
        UINT ShowMenu(const TrayMenuState& state);

    private:
        bool Add();
        HWND m_owner = nullptr;
        UINT m_message = 0;
        HICON m_icon = nullptr;
        std::wstring m_tooltip;
        bool m_added = false;
    };
}
