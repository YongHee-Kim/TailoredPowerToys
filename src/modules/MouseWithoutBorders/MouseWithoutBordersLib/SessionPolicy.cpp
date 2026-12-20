#include "SessionPolicy.h"
#include "Common.h"

#include <Windows.h>

namespace mwb
{
    bool AllowNonConsoleSessions(const SessionPolicyInputs& in) noexcept
    {
        const bool optedIn = in.debugBuild && (in.settingAllowNonConsole || in.envAllowNonConsole);
        return optedIn && !in.serviceMode && !in.runningAsSystem && EqualsIgnoreCaseAscii(in.desktopName, L"default");
    }


    bool ReadAllowNonConsoleEnv()
    {
        wchar_t buf[8]{};
        const DWORD n = GetEnvironmentVariableW(L"POWERTOYS_MWB_ALLOW_NONCONSOLE", buf, static_cast<DWORD>(std::size(buf)));
        return n == 1 && buf[0] == L'1';
    }

    std::wstring CurrentDesktopName()
    {
        HDESK desk = OpenInputDesktop(0, FALSE, GENERIC_READ);
        if (!desk)
            return {};
        wchar_t name[256]{};
        DWORD needed = 0;
        std::wstring result;
        if (GetUserObjectInformationW(desk, UOI_NAME, name, sizeof(name), &needed))
            result = name;
        CloseDesktop(desk);
        return result;
    }

    bool IsRunningAsSystem()
    {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
            return false;
        DWORD size = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &size);
        Bytes buffer(size);
        bool system = false;
        if (size && GetTokenInformation(token, TokenUser, buffer.data(), size, &size))
        {
            const auto* tu = reinterpret_cast<const TOKEN_USER*>(buffer.data());
            system = IsWellKnownSid(tu->User.Sid, WinLocalSystemSid) != FALSE;
        }
        CloseHandle(token);
        return system;
    }
}