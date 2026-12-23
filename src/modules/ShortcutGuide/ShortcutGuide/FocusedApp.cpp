#include "pch.h"

#include "FocusedApp.h"

namespace ShortcutGuide
{
    namespace
    {
        std::wstring ProcessPath(DWORD pid)
        {
            // The limited right also works for elevated apps when PowerToys itself is not elevated.
            wil::unique_handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
            if (!process)
            {
                return {};
            }
            std::wstring path(32768, L'\0');
            DWORD length = static_cast<DWORD>(path.size());
            if (!QueryFullProcessImageNameW(process.get(), 0, path.data(), &length))
            {
                return {};
            }
            path.resize(length);
            return path;
        }

        bool EndsWithInsensitive(std::wstring_view text, std::wstring_view suffix) noexcept
        {
            return text.size() >= suffix.size() &&
                   _wcsnicmp(text.data() + text.size() - suffix.size(), suffix.data(), suffix.size()) == 0;
        }

        // Store apps are hosted by ApplicationFrameHost.exe. The real process owns a child window.
        std::wstring HostedAppPath(HWND frame, DWORD framePid)
        {
            struct Search
            {
                DWORD framePid;
                DWORD appPid;
            } search{ framePid, 0 };
            EnumChildWindows(
                frame,
                [](HWND child, LPARAM param) -> BOOL {
                    auto* state = reinterpret_cast<Search*>(param);
                    DWORD pid = 0;
                    GetWindowThreadProcessId(child, &pid);
                    if (pid != 0 && pid != state->framePid)
                    {
                        state->appPid = pid;
                        return FALSE;
                    }
                    return TRUE;
                },
                reinterpret_cast<LPARAM>(&search));
            return search.appPid != 0 ? ProcessPath(search.appPid) : std::wstring{};
        }

        std::wstring VersionString(const std::vector<BYTE>& data, WORD language, WORD codePage, const wchar_t* name)
        {
            const std::wstring query = std::format(L"\\StringFileInfo\\{:04x}{:04x}\\{}", language, codePage, name);
            wchar_t* value = nullptr;
            UINT length = 0;
            if (!VerQueryValueW(data.data(), query.c_str(), reinterpret_cast<void**>(&value), &length) || length == 0)
            {
                return {};
            }
            std::wstring text(value, wcsnlen(value, length));
            while (!text.empty() && iswspace(text.back()))
            {
                text.pop_back();
            }
            return text;
        }
    }

    FocusedApp DescribeExecutable(const std::wstring& exePath)
    {
        FocusedApp app;
        app.exePath = exePath;
        app.exeName = std::filesystem::path(exePath).filename().wstring();
        app.displayName = std::filesystem::path(exePath).stem().wstring();

        DWORD ignored = 0;
        const DWORD size = GetFileVersionInfoSizeW(exePath.c_str(), &ignored);
        std::vector<BYTE> data(size);
        if (size == 0 || !GetFileVersionInfoW(exePath.c_str(), 0, size, data.data()))
        {
            return app;
        }

        struct Translation
        {
            WORD language;
            WORD codePage;
        }* translations = nullptr;
        UINT bytes = 0;
        if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&translations), &bytes) || bytes < sizeof(Translation))
        {
            return app;
        }

        app.version = VersionString(data, translations[0].language, translations[0].codePage, L"ProductVersion");
        const std::wstring description = VersionString(data, translations[0].language, translations[0].codePage, L"FileDescription");
        // Some apps put a sentence here. The executable name is a better title than that.
        if (!description.empty() && description.size() <= 32)
        {
            app.displayName = description;
        }
        return app;
    }

    std::optional<FocusedApp> DetectFocusedApp(HWND foregroundWindow)
    {
        const HWND window = foregroundWindow != nullptr ? GetAncestor(foregroundWindow, GA_ROOT) : nullptr;
        if (window == nullptr || !IsWindowVisible(window))
        {
            return std::nullopt;
        }

        wchar_t className[256]{};
        GetClassNameW(window, className, ARRAYSIZE(className));
        for (const wchar_t* shellClass : { L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd" })
        {
            if (wcscmp(className, shellClass) == 0)
            {
                return std::nullopt;
            }
        }

        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        std::wstring path = ProcessPath(pid);
        if (EndsWithInsensitive(path, L"\\ApplicationFrameHost.exe"))
        {
            path = HostedAppPath(window, pid);
        }
        if (path.empty())
        {
            return std::nullopt;
        }
        for (const wchar_t* shellExe : { L"\\StartMenuExperienceHost.exe", L"\\SearchHost.exe", L"\\ShellExperienceHost.exe", L"\\LockApp.exe" })
        {
            if (EndsWithInsensitive(path, shellExe))
            {
                return std::nullopt;
            }
        }
        return DescribeExecutable(path);
    }

    std::wstring PathWithVariables(const std::wstring& path)
    {
        // Most specific first: the AppData folders are inside the user profile.
        for (const wchar_t* variable : { L"LOCALAPPDATA", L"APPDATA", L"USERPROFILE", L"ProgramFiles(x86)", L"ProgramFiles" })
        {
            wchar_t value[MAX_PATH]{};
            const DWORD length = GetEnvironmentVariableW(variable, value, ARRAYSIZE(value));
            if (length > 0 && length < ARRAYSIZE(value) && path.size() > length &&
                _wcsnicmp(path.c_str(), value, length) == 0 && path[length] == L'\\')
            {
                return std::format(L"%{}%{}", variable, path.substr(length));
            }
        }
        return path;
    }
}
