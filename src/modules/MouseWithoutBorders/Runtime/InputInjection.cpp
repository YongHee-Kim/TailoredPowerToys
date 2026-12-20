#include "pch.h"

#include "InputInjection.h"

#include "Constants.h"

namespace mwbrt
{
    Rect PrimaryScreenRect() noexcept
    {
        return Rect{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    }

    Rect VirtualDesktopRect() noexcept
    {
        const int x = GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
        return Rect{ x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN), y + GetSystemMetrics(SM_CYVIRTUALSCREEN) };
    }

    Point CursorPos() noexcept
    {
        POINT pt{};
        GetCursorPos(&pt);
        return Point{ pt.x, pt.y };
    }

    void InjectKey(const mwb::KeyInjection& key) noexcept
    {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = key.vk;
        in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(key.vk, MAPVK_VK_TO_VSC));
        in.ki.dwFlags = (key.keyUp ? KEYEVENTF_KEYUP : 0u) | (key.extended ? KEYEVENTF_EXTENDEDKEY : 0u);
        in.ki.dwExtraInfo = kInjectedTag;
        SendInput(1, &in, sizeof(INPUT));
    }

    Point InjectMouse(const mwb::Packet& packet) noexcept
    {
        const int32_t msg = packet.MouseFlags();
        const int32_t x = packet.MouseX();
        const int32_t y = packet.MouseY();
        const int32_t wheel = packet.WheelDelta();

        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwExtraInfo = kInjectedTag;
        DWORD flags = mwb::MouseMessageToEventFlags(msg);
        if (msg == mwb::WM_MOUSEWHEEL_ID || msg == mwb::WM_MOUSEHWHEEL_ID)
        {
            in.mi.mouseData = static_cast<DWORD>(wheel);
        }
        else if (msg == mwb::WM_XBUTTONDOWN_ID || msg == mwb::WM_XBUTTONUP_ID)
        {
            const uint32_t data = static_cast<uint32_t>(wheel);
            const uint32_t hi = (data >> 16) & 0xFFFF;
            in.mi.mouseData = hi != 0 ? hi : (data & 0xFFFF);
        }

        if (mwb::IsRelativeMouse(x, y))
        {
            const auto d = mwb::DecodeRelative(x, y);
            if (d.dx != 0 || d.dy != 0)
            {
                flags |= MOUSEEVENTF_MOVE;
                in.mi.dx = d.dx;
                in.mi.dy = d.dy;
            }
        }
        else
        {
            flags |= MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
            in.mi.dx = ClampUniversal(x);
            in.mi.dy = ClampUniversal(y);
        }
        in.mi.dwFlags = flags;
        SendInput(1, &in, sizeof(INPUT));
        return CursorPos();
    }

    namespace
    {
        void InjectKeys(const std::vector<uint8_t>& vks, bool up) noexcept
        {
            for (const auto vk : vks)
            {
                mwb::KeyInjection k;
                k.vk = vk;
                k.keyUp = up;
                k.extended = vk == VK_RCONTROL || vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN;
                InjectKey(k);
            }
        }
    }

    void InjectKeyUps(const std::vector<uint8_t>& vks) noexcept
    {
        InjectKeys(vks, true);
    }

    void InjectKeyDowns(const std::vector<uint8_t>& vks) noexcept
    {
        InjectKeys(vks, false);
    }

    void NudgeIdle() noexcept
    {
        SetThreadExecutionState(ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_MOVE;
        in.mi.dwExtraInfo = kInjectedTag;
        SendInput(1, &in, sizeof(INPUT));
    }
}
