#pragma once

// SendInput-based injection for the controlled side (protocol spec §7.1/§7.2). All injected input
// is tagged with kInjectedTag so our own low-level hooks skip it.

#include "RuntimeLogic.h"

#include <MessageFrame.h>

#include <vector>

namespace mwbrt
{
    Rect PrimaryScreenRect() noexcept;
    Rect VirtualDesktopRect() noexcept;
    Point CursorPos() noexcept;

    void InjectKey(const mwb::KeyInjection& key) noexcept;
    // Injects a decoded Mouse packet. Returns the resulting cursor position.
    Point InjectMouse(const mwb::Packet& packet) noexcept;
    // Key-ups for each virtual key.
    void InjectKeyUps(const std::vector<uint8_t>& vks) noexcept;
    void InjectKeyDowns(const std::vector<uint8_t>& vks) noexcept;
    // Tiny zero-distance mouse poke used to reset idle timers (Awake).
    void NudgeIdle() noexcept;
}
