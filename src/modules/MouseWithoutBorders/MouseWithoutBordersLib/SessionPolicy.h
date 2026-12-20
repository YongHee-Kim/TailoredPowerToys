#pragma once

// Session policy (§12).

#include <cstdint>
#include <string>
#include <string_view>

namespace mwb
{
    struct SessionPolicyInputs
    {
        bool debugBuild = false;             // opt-in honoured only in Debug builds
        bool settingAllowNonConsole = false; // settings AllowNonConsoleSessions
        bool envAllowNonConsole = false;     // POWERTOYS_MWB_ALLOW_NONCONSOLE == "1"
        bool serviceMode = false;
        bool runningAsSystem = false;
        std::wstring desktopName = L"default";
    };

    bool AllowNonConsoleSessions(const SessionPolicyInputs& in) noexcept;
    constexpr bool IsSessionAllowed(int64_t sessionId, int64_t activeConsoleSessionId, bool allowNonConsole) noexcept
    {
        return sessionId >= 0 && (sessionId == activeConsoleSessionId || allowNonConsole);
    }

    constexpr bool IsDebugBuild() noexcept
    {
#ifdef _DEBUG
        return true;
#else
        return false;
#endif
    }

    // Reads POWERTOYS_MWB_ALLOW_NONCONSOLE.
    bool ReadAllowNonConsoleEnv();
    // Name of the current thread's input desktop ("default", "winlogon", ...). Empty on failure.
    std::wstring CurrentDesktopName();
    bool IsRunningAsSystem();
}
