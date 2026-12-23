// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "pch.h"

#include "PatternCheatsheet.h"
#include "resource.h"

#include <PowerRenameEnum.h>
#include <PowerRenameInterfaces.h>
#include <PowerRenameItem.h>
#include <PowerRenameManager.h>
#include <PowerRenameMRU.h>
#include <PowerRenameRegEx.h>
#include <Settings.h>

#include <common/Display/dpi_aware.h>
#include <common/logger/logger.h>
#include <common/Themes/theme_helpers.h>
#include <common/Themes/windows_colors.h>
#include <common/utils/gpo.h>
#include <common/utils/logger_helper.h>
#include <common/utils/process_path.h>

#include <tlhelp32.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// Required by PowerRenameLib (CPowerRenameManager::_Init calls CreateMsgWindow(g_hostHInst, ...)).
HINSTANCE g_hostHInst = nullptr;

namespace
{
    constexpr wchar_t kWindowClassName[] = L"PowerToys_PowerRename_UI";
    constexpr wchar_t kWindowTitle[] = L"PowerRename";
    constexpr wchar_t kNamedPipePrefix[] = L"\\\\.\\pipe\\powertoys_powerrenameinput_";

    constexpr UINT WM_APP_REGEX_COMPLETED = WM_APP + 101;
    constexpr UINT WM_APP_RENAME_COMPLETED = WM_APP + 102;

    constexpr wchar_t kRunnerExeName[] = L"PowerToys.exe";

    constexpr ULONGLONG kPipeConnectTimeoutMs = 5000;
    constexpr size_t kTermBufferSize = 4096;
    constexpr float kBaseFontSize = 15.0f;
    constexpr float kLeftPaneLogicalWidth = 360.0f;
    constexpr int kMinLogicalWidth = 920;
    constexpr int kMinLogicalHeight = 560;
    constexpr int kActiveBurstFrames = 8;

    constexpr DWORD kDefaultUnpersistedFlags =
        PowerRenameFlags::EnumerateItems | PowerRenameFlags::MetadataSourceEXIF;
    constexpr DWORD kAllCasingFlags =
        PowerRenameFlags::Lowercase |
        PowerRenameFlags::Uppercase |
        PowerRenameFlags::TitleCase |
        PowerRenameFlags::Capitalized |
        PowerRenameFlags::SentenceCase;
    constexpr DWORD kAllApplyToFlags =
        PowerRenameFlags::NameOnly | PowerRenameFlags::ExtensionOnly;
    constexpr DWORD kAllFileTimeFlags =
        PowerRenameFlags::CreationTime |
        PowerRenameFlags::ModificationTime |
        PowerRenameFlags::AccessTime;
    constexpr DWORD kAllMetadataSourceFlags =
        PowerRenameFlags::MetadataSourceEXIF | PowerRenameFlags::MetadataSourceXMP;

    std::string WideToUtf8(std::wstring_view wide)
    {
        if (wide.empty())
        {
            return {};
        }
        const int needed = WideCharToMultiByte(
            CP_UTF8,
            0,
            wide.data(),
            static_cast<int>(wide.size()),
            nullptr,
            0,
            nullptr,
            nullptr);
        if (needed <= 0)
        {
            return {};
        }
        std::string utf8(static_cast<size_t>(needed), '\0');
        WideCharToMultiByte(
            CP_UTF8,
            0,
            wide.data(),
            static_cast<int>(wide.size()),
            utf8.data(),
            needed,
            nullptr,
            nullptr);
        return utf8;
    }

    std::wstring Utf8ToWide(std::string_view utf8)
    {
        if (utf8.empty())
        {
            return {};
        }
        const int needed = MultiByteToWideChar(
            CP_UTF8,
            0,
            utf8.data(),
            static_cast<int>(utf8.size()),
            nullptr,
            0);
        if (needed <= 0)
        {
            return {};
        }
        std::wstring wide(static_cast<size_t>(needed), L'\0');
        MultiByteToWideChar(
            CP_UTF8,
            0,
            utf8.data(),
            static_cast<int>(utf8.size()),
            wide.data(),
            needed);
        return wide;
    }

    void CopyUtf8ToBuffer(std::array<char, kTermBufferSize>& buf, std::string_view text) noexcept
    {
        size_t len = std::min(text.size(), buf.size() - 1);
        while (len > 0 && len < text.size() && (static_cast<unsigned char>(text[len]) & 0xC0) == 0x80)
        {
            --len;
        }
        if (len > 0)
        {
            std::memcpy(buf.data(), text.data(), len);
        }
        buf[len] = '\0';
    }

    void AppendUtf8ToBuffer(std::array<char, kTermBufferSize>& buf, std::string_view text) noexcept
    {
        const size_t currentLen = strnlen(buf.data(), buf.size() - 1);
        const size_t available = (buf.size() - 1) - currentLen;
        size_t copyLen = std::min(text.size(), available);
        while (copyLen > 0 && copyLen < text.size() && (static_cast<unsigned char>(text[copyLen]) & 0xC0) == 0x80)
        {
            --copyLen;
        }
        if (copyLen > 0)
        {
            std::memcpy(buf.data() + currentLen, text.data(), copyLen);
            buf[currentLen + copyLen] = '\0';
        }
    }

    bool StartsWithInsensitive(std::wstring_view text, std::wstring_view prefix) noexcept
    {
        if (text.size() < prefix.size())
        {
            return false;
        }
        return _wcsnicmp(text.data(), prefix.data(), prefix.size()) == 0;
    }

    std::wstring NormalizePathKey(std::wstring_view rawPath)
    {
        std::wstring normalized(rawPath);
        std::replace(normalized.begin(), normalized.end(), L'/', L'\\');
        // Trim trailing backslashes except for drive roots like "C:\".
        while (normalized.size() > 3 && normalized.back() == L'\\')
        {
            normalized.pop_back();
        }
        if (normalized.size() == 2 && normalized[1] == L':')
        {
            normalized.push_back(L'\\');
        }
        std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](wchar_t ch) {
            return static_cast<wchar_t>(std::towlower(ch));
        });
        return normalized;
    }

    void AppendUniquePaths(std::vector<std::wstring>& target, const std::vector<std::wstring>& incoming)
    {
        std::unordered_set<std::wstring> seen;
        seen.reserve(target.size() + incoming.size());
        for (const auto& existing : target)
        {
            seen.insert(NormalizePathKey(existing));
        }
        for (const auto& candidate : incoming)
        {
            if (candidate.empty())
            {
                continue;
            }
            std::wstring key = NormalizePathKey(candidate);
            if (seen.insert(std::move(key)).second)
            {
                target.push_back(candidate);
            }
        }
    }

    // Incremental UTF-16LE '?' delimited decoder that preserves odd bytes and partial paths across ReadFile chunks.
    class PipePathDecoder
    {
    public:
        void Feed(const uint8_t* bytes, size_t byteCount, std::vector<std::wstring>& outPaths)
        {
            size_t offset = 0;

            if (m_hasPendingByte && byteCount > 0)
            {
                const uint16_t codeUnit =
                    static_cast<uint16_t>(m_pendingByte) |
                    (static_cast<uint16_t>(bytes[0]) << 8);
                m_hasPendingByte = false;
                offset = 1;
                PushCodeUnit(static_cast<wchar_t>(codeUnit), outPaths);
            }

            while (offset + 1 < byteCount)
            {
                const uint16_t codeUnit =
                    static_cast<uint16_t>(bytes[offset]) |
                    (static_cast<uint16_t>(bytes[offset + 1]) << 8);
                offset += 2;
                PushCodeUnit(static_cast<wchar_t>(codeUnit), outPaths);
            }

            if (offset < byteCount)
            {
                m_pendingByte = bytes[offset];
                m_hasPendingByte = true;
            }
        }

        void Flush(std::vector<std::wstring>& outPaths)
        {
            if (!m_partialPath.empty())
            {
                outPaths.push_back(std::move(m_partialPath));
                m_partialPath.clear();
            }
            m_hasPendingByte = false;
            m_pendingByte = 0;
        }

    private:
        void PushCodeUnit(wchar_t ch, std::vector<std::wstring>& outPaths)
        {
            if (m_isFirstCodeUnit)
            {
                m_isFirstCodeUnit = false;
                if (ch == 0xFEFF)
                {
                    return;
                }
            }

            if (ch == L'?' || ch == L'\0')
            {
                if (!m_partialPath.empty())
                {
                    outPaths.push_back(std::move(m_partialPath));
                    m_partialPath.clear();
                }
            }
            else
            {
                m_partialPath.push_back(ch);
            }
        }

        bool m_isFirstCodeUnit = true;
        bool m_hasPendingByte = false;
        uint8_t m_pendingByte = 0;
        std::wstring m_partialPath;
    };

    void ReadPathsFromHandle(HANDLE handle, std::vector<std::wstring>& outPaths)
    {
        if (handle == nullptr || handle == INVALID_HANDLE_VALUE)
        {
            return;
        }

        PipePathDecoder decoder;
        std::array<uint8_t, 8192> buffer{};
        for (;;)
        {
            DWORD bytesRead = 0;
            const BOOL ok = ReadFile(
                handle,
                buffer.data(),
                static_cast<DWORD>(buffer.size()),
                &bytesRead,
                nullptr);
            if (!ok)
            {
                const DWORD err = GetLastError();
                if (err != ERROR_BROKEN_PIPE && err != ERROR_HANDLE_EOF)
                {
                    Logger::warn("PowerRenameUI: ReadFile on input pipe failed (err={})", err);
                }
                break;
            }
            if (bytesRead == 0)
            {
                break;
            }
            decoder.Feed(buffer.data(), bytesRead, outPaths);
        }
        decoder.Flush(outPaths);
    }

    void ReadPathsFromNamedPipe(const std::wstring& pipeName, std::vector<std::wstring>& outPaths)
    {
        const ULONGLONG deadline = GetTickCount64() + kPipeConnectTimeoutMs;
        wil::unique_handle pipe;

        for (;;)
        {
            HANDLE h = CreateFileW(
                pipeName.c_str(),
                GENERIC_READ,
                0,
                nullptr,
                OPEN_EXISTING,
                0,
                nullptr);
            if (h != INVALID_HANDLE_VALUE)
            {
                pipe.reset(h);
                break;
            }

            const DWORD err = GetLastError();
            if (err != ERROR_PIPE_BUSY && err != ERROR_FILE_NOT_FOUND)
            {
                Logger::warn(L"PowerRenameUI: CreateFileW failed for pipe '{}' (err={})", pipeName, err);
                return;
            }

            const ULONGLONG now = GetTickCount64();
            if (now >= deadline)
            {
                Logger::warn(L"PowerRenameUI: Timed out waiting for pipe '{}'", pipeName);
                return;
            }

            const DWORD remaining = static_cast<DWORD>(deadline - now);
            if (err == ERROR_PIPE_BUSY)
            {
                WaitNamedPipeW(pipeName.c_str(), std::min<DWORD>(remaining, 250));
            }
            else
            {
                Sleep(std::min<DWORD>(remaining, 50));
            }
        }

        ReadPathsFromHandle(pipe.get(), outPaths);
    }

    std::vector<std::wstring> GatherStartupInputPaths()
    {
        std::vector<std::wstring> paths;
        std::vector<std::wstring> pipeArgs;
        std::vector<std::wstring> cliPaths;

        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv != nullptr)
        {
            const auto freeArgv = wil::scope_exit([argv]() noexcept { LocalFree(argv); });
            for (int i = 1; i < argc; ++i)
            {
                if (argv[i] == nullptr || argv[i][0] == L'\0')
                {
                    continue;
                }
                std::wstring_view arg(argv[i]);
                if (StartsWithInsensitive(arg, kNamedPipePrefix))
                {
                    pipeArgs.emplace_back(arg);
                }
                else
                {
                    cliPaths.emplace_back(arg);
                }
            }
        }

        for (const auto& pipeName : pipeArgs)
        {
            ReadPathsFromNamedPipe(pipeName, paths);
        }

        AppendUniquePaths(paths, cliPaths);

        // Read inherited STD_INPUT_HANDLE pipe when no named pipe or CLI path arguments were provided.
        if (pipeArgs.empty() && cliPaths.empty())
        {
            HANDLE hStdin = GetStdHandle(STD_INPUT_HANDLE);
            if (hStdin != nullptr && hStdin != INVALID_HANDLE_VALUE && GetFileType(hStdin) == FILE_TYPE_PIPE)
            {
                ReadPathsFromHandle(hStdin, paths);
            }
        }

        std::vector<std::wstring> deduped;
        AppendUniquePaths(deduped, paths);
        return deduped;
    }

    // Zero-ATL COM event sink forwarding worker thread notifications to the UI HWND via PostMessageW.
    class PowerRenameEvents final : public IPowerRenameManagerEvents
    {
    public:
        explicit PowerRenameEvents(HWND hwnd) noexcept :
            m_hwnd(hwnd)
        {
        }

        void Detach() noexcept
        {
            m_hwnd.store(nullptr, std::memory_order_release);
        }

        IFACEMETHODIMP QueryInterface(_In_ REFIID riid, _COM_Outptr_ void** ppv) override
        {
            if (ppv == nullptr)
            {
                return E_POINTER;
            }
            if (riid == IID_IUnknown || riid == __uuidof(IPowerRenameManagerEvents))
            {
                *ppv = static_cast<IPowerRenameManagerEvents*>(this);
                AddRef();
                return S_OK;
            }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }

        IFACEMETHODIMP_(ULONG) AddRef() override
        {
            return m_refCount.fetch_add(1, std::memory_order_relaxed) + 1;
        }

        IFACEMETHODIMP_(ULONG) Release() override
        {
            const ULONG count = m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1;
            if (count == 0)
            {
                delete this;
            }
            return count;
        }

        IFACEMETHODIMP OnRename(_In_ IPowerRenameItem*) override
        {
            return S_OK;
        }

        IFACEMETHODIMP OnError(_In_ IPowerRenameItem*) override
        {
            return S_OK;
        }

        IFACEMETHODIMP OnRegExStarted(_In_ DWORD) override
        {
            return S_OK;
        }

        IFACEMETHODIMP OnRegExCanceled(_In_ DWORD) override
        {
            return S_OK;
        }

        IFACEMETHODIMP OnRegExCompleted(_In_ DWORD) override
        {
            if (HWND hwnd = m_hwnd.load(std::memory_order_acquire))
            {
                PostMessageW(hwnd, WM_APP_REGEX_COMPLETED, 0, 0);
            }
            return S_OK;
        }

        IFACEMETHODIMP OnRenameStarted() override
        {
            return S_OK;
        }

        IFACEMETHODIMP OnRenameCompleted(_In_ bool closeUIWindowAfterRenaming) override
        {
            if (HWND hwnd = m_hwnd.load(std::memory_order_acquire))
            {
                PostMessageW(hwnd, WM_APP_RENAME_COMPLETED, closeUIWindowAfterRenaming ? 1 : 0, 0);
            }
            return S_OK;
        }

    private:
        ~PowerRenameEvents() = default;

        std::atomic<ULONG> m_refCount{ 1 };
        std::atomic<HWND> m_hwnd{ nullptr };
    };

    struct ThemePalette
    {
        ImVec4 windowBg;
        ImVec4 cardBg;
        ImVec4 headerBg;
        ImVec4 border;
        ImVec4 textPrimary;
        ImVec4 textSecondary;
        ImVec4 accent;
        ImVec4 accentHover;
        ImVec4 accentActive;
        ImVec4 accentText;
        ImVec4 warningText;
        ImVec4 warningBg;
        ImVec4 errorText;
        ImVec4 controlBg;
        ImVec4 controlHover;
        ImVec4 controlActive;
        ImVec4 dirBadgeBg;
        ImVec4 fileBadgeBg;
        ImVec4 badgeText;
    };

    ImVec4 GetSystemAccentVec4(bool darkMode) noexcept
    {
        try
        {
            const auto c = WindowsColors::get_accent_color();
            return ImVec4(c.R / 255.0f, c.G / 255.0f, c.B / 255.0f, 1.0f);
        }
        catch (...)
        {
            return darkMode ? ImVec4(0.376f, 0.722f, 1.0f, 1.0f) : ImVec4(0.0f, 0.404f, 0.753f, 1.0f);
        }
    }

    ImVec4 PickReadableTextOnColor(const ImVec4& bg) noexcept
    {
        const float luminance = 0.2126f * bg.x + 0.7152f * bg.y + 0.0722f * bg.z;
        return luminance > 0.58f ? ImVec4(0.06f, 0.06f, 0.08f, 1.0f) : ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
    }

    ThemePalette BuildPalette(bool darkMode) noexcept
    {
        const ImVec4 accent = GetSystemAccentVec4(darkMode);
        const ImVec4 accentHover(
            std::min(1.0f, accent.x + 0.08f),
            std::min(1.0f, accent.y + 0.08f),
            std::min(1.0f, accent.z + 0.08f),
            1.0f);
        const ImVec4 accentActive(
            std::max(0.0f, accent.x - 0.08f),
            std::max(0.0f, accent.y - 0.08f),
            std::max(0.0f, accent.z - 0.08f),
            1.0f);
        const ImVec4 accentText = PickReadableTextOnColor(accent);

        if (darkMode)
        {
            return ThemePalette{
                .windowBg = ImVec4(0.125f, 0.125f, 0.133f, 1.0f),
                .cardBg = ImVec4(0.165f, 0.165f, 0.176f, 1.0f),
                .headerBg = ImVec4(0.196f, 0.196f, 0.212f, 1.0f),
                .border = ImVec4(0.255f, 0.255f, 0.275f, 1.0f),
                .textPrimary = ImVec4(0.953f, 0.953f, 0.961f, 1.0f),
                .textSecondary = ImVec4(0.620f, 0.620f, 0.660f, 1.0f),
                .accent = accent,
                .accentHover = accentHover,
                .accentActive = accentActive,
                .accentText = accentText,
                .warningText = ImVec4(1.0f, 0.78f, 0.34f, 1.0f),
                .warningBg = ImVec4(0.32f, 0.22f, 0.09f, 1.0f),
                .errorText = ImVec4(1.0f, 0.48f, 0.48f, 1.0f),
                .controlBg = ImVec4(0.212f, 0.212f, 0.227f, 1.0f),
                .controlHover = ImVec4(0.267f, 0.267f, 0.286f, 1.0f),
                .controlActive = ImVec4(0.180f, 0.180f, 0.196f, 1.0f),
                .dirBadgeBg = ImVec4(0.16f, 0.31f, 0.46f, 1.0f),
                .fileBadgeBg = ImVec4(0.25f, 0.25f, 0.28f, 1.0f),
                .badgeText = ImVec4(0.94f, 0.96f, 0.99f, 1.0f),
            };
        }

        return ThemePalette{
            .windowBg = ImVec4(0.953f, 0.953f, 0.961f, 1.0f),
            .cardBg = ImVec4(1.000f, 1.000f, 1.000f, 1.0f),
            .headerBg = ImVec4(0.930f, 0.933f, 0.945f, 1.0f),
            .border = ImVec4(0.831f, 0.831f, 0.859f, 1.0f),
            .textPrimary = ImVec4(0.098f, 0.098f, 0.118f, 1.0f),
            .textSecondary = ImVec4(0.431f, 0.431f, 0.471f, 1.0f),
            .accent = accent,
            .accentHover = accentHover,
            .accentActive = accentActive,
            .accentText = accentText,
            .warningText = ImVec4(0.62f, 0.36f, 0.02f, 1.0f),
            .warningBg = ImVec4(1.0f, 0.95f, 0.84f, 1.0f),
            .errorText = ImVec4(0.76f, 0.12f, 0.12f, 1.0f),
            .controlBg = ImVec4(0.918f, 0.918f, 0.933f, 1.0f),
            .controlHover = ImVec4(0.863f, 0.863f, 0.886f, 1.0f),
            .controlActive = ImVec4(0.816f, 0.816f, 0.843f, 1.0f),
            .dirBadgeBg = ImVec4(0.11f, 0.40f, 0.65f, 1.0f),
            .fileBadgeBg = ImVec4(0.86f, 0.87f, 0.90f, 1.0f),
            .badgeText = ImVec4(0.12f, 0.12f, 0.14f, 1.0f),
        };
    }

    struct AppState
    {
        HINSTANCE hInstance = nullptr;
        HWND hwnd = nullptr;
        wil::com_ptr<ID3D11Device> d3dDevice;
        wil::com_ptr<ID3D11DeviceContext> d3dContext;
        wil::com_ptr<IDXGISwapChain> swapChain;
        wil::com_ptr<ID3D11RenderTargetView> renderTargetView;

        UINT dpi = DPIAware::DEFAULT_DPI;
        bool darkMode = true;
        ThemePalette palette = BuildPalette(true);
        bool pendingStyleUpdate = true;
        bool occluded = false;
        UINT pendingResizeWidth = 0;
        UINT pendingResizeHeight = 0;
        int activeFrames = kActiveBurstFrames;

        std::wstring exeDirectory;

        // Settings & persisted state.
        bool persistState = true;
        bool mruEnabled = true;
        int lastLoadedWidthDip = LastRunSettings::DEFAULT_WINDOW_WIDTH;
        int lastLoadedHeightDip = LastRunSettings::DEFAULT_WINDOW_HEIGHT;

        // PowerRenameLib COM objects (UI thread only).
        Microsoft::WRL::ComPtr<IPowerRenameManager> manager;
        Microsoft::WRL::ComPtr<IPowerRenameRegEx> regEx;
        Microsoft::WRL::ComPtr<IPowerRenameItemFactory> itemFactory;
        Microsoft::WRL::ComPtr<PowerRenameEvents> events;
        DWORD eventsCookie = 0;
        Microsoft::WRL::ComPtr<IPowerRenameMRU> searchMru;
        Microsoft::WRL::ComPtr<IPowerRenameMRU> replaceMru;

        std::vector<std::wstring> inputPaths;
        std::array<char, kTermBufferSize> searchBuf{};
        std::array<char, kTermBufferSize> replaceBuf{};
        std::vector<std::string> searchMruCache;
        std::vector<std::string> replaceMruCache;
        std::vector<std::string> exifPatternsCache;
        std::vector<std::string> xmpPatternsCache;

        // Runner (PowerToys.exe) lifetime: PowerRename is launched by Explorer, not the runner,
        // so it watches the runner process and closes itself when the runner exits.
        wil::unique_handle runnerProcess;
        bool runnerExited = false;
        bool renameInProgress = false;

        DWORD flags = kDefaultUnpersistedFlags;
        DWORD filter = PowerRenameFilters::None;
        bool searchTermValid = true;
        bool regexRunning = false;

        UINT totalCount = 0;
        UINT visibleCount = 0;
        UINT selectedCount = 0;
        UINT renamingCount = 0;

        // Deferred mutations executed safely outside ImGui frame rendering.
        bool pendingAddFiles = false;
        bool pendingAddFolder = false;
        bool pendingClear = false;
        bool pendingSwitchFilter = false;
        bool pendingApply = false;
        bool pendingApplyClose = false;
        bool pendingSelectAllAction = false;
        bool pendingSelectAllValue = false;
        bool pendingToggleItemAction = false;
        int pendingToggleItemId = -1;
        bool pendingToggleItemValue = false;
        bool pendingOpenSettings = false;
        bool pendingRefreshCounts = false;
        std::vector<std::wstring> pendingDroppedPaths;

        void RequestFrames(int count = kActiveBurstFrames) noexcept
        {
            activeFrames = std::max(activeFrames, count);
        }

        float GetDpiScale() const noexcept
        {
            return static_cast<float>(dpi) / static_cast<float>(DPIAware::DEFAULT_DPI);
        }
    };

    bool CanApply(const AppState& state) noexcept
    {
        if (state.renamingCount == 0)
        {
            return false;
        }
        if ((state.flags & PowerRenameFlags::UseRegularExpressions) != 0 && !state.searchTermValid)
        {
            return false;
        }
        return true;
    }

    void RefreshMruCaches(AppState& state)
    {
        state.searchMruCache.clear();
        if (state.searchMru)
        {
            for (const auto& item : state.searchMru->GetMRUStrings())
            {
                if (!item.empty())
                {
                    state.searchMruCache.push_back(WideToUtf8(item));
                }
            }
        }

        state.replaceMruCache.clear();
        if (state.replaceMru)
        {
            for (const auto& item : state.replaceMru->GetMRUStrings())
            {
                if (!item.empty())
                {
                    state.replaceMruCache.push_back(WideToUtf8(item));
                }
            }
        }
    }

    void LoadMetadataPatternCaches(AppState& state)
    {
        state.exifPatternsCache.clear();
        for (const auto& name : PowerRenameLib::MetadataPatternExtractor::GetSupportedPatterns(PowerRenameLib::MetadataType::EXIF))
        {
            state.exifPatternsCache.push_back("$" + WideToUtf8(name));
        }

        state.xmpPatternsCache.clear();
        for (const auto& name : PowerRenameLib::MetadataPatternExtractor::GetSupportedPatterns(PowerRenameLib::MetadataType::XMP))
        {
            state.xmpPatternsCache.push_back("$" + WideToUtf8(name));
        }
    }

    void RefreshCountsAndValidation(AppState& state)
    {
        state.totalCount = 0;
        state.visibleCount = 0;
        state.selectedCount = 0;
        state.renamingCount = 0;
        state.searchTermValid = true;

        if (state.regEx)
        {
            bool valid = true;
            if (SUCCEEDED(state.regEx->GetSearchTermValid(&valid)))
            {
                state.searchTermValid = valid;
            }
        }

        if (state.manager)
        {
            DWORD currentFilter = PowerRenameFilters::None;
            if (SUCCEEDED(state.manager->GetFilter(&currentFilter)))
            {
                state.filter = currentFilter;
            }
            state.manager->GetItemCount(&state.totalCount);
            if (state.totalCount > 0)
            {
                state.manager->GetVisibleItemCount(&state.visibleCount);
                state.manager->GetSelectedItemCount(&state.selectedCount);
                state.manager->GetRenameItemCount(&state.renamingCount);
            }
        }
        state.RequestFrames();
    }

    void ShutdownManager(AppState& state) noexcept
    {
        if (state.events)
        {
            state.events->Detach();
        }
        if (state.manager && state.eventsCookie != 0)
        {
            state.manager->UnAdvise(state.eventsCookie);
            state.eventsCookie = 0;
        }
        if (state.manager)
        {
            state.manager->Shutdown();
        }
        state.regEx.Reset();
        state.itemFactory.Reset();
        state.manager.Reset();
        state.events.Reset();
        state.regexRunning = false;
    }

    HRESULT CreateShellItemArrayFromPaths(const std::vector<std::wstring>& paths, IShellItemArray** outArray)
    {
        *outArray = nullptr;
        std::vector<PIDLIST_ABSOLUTE> pidls;
        pidls.reserve(paths.size());
        const auto freePidls = wil::scope_exit([&pidls]() noexcept {
            for (PIDLIST_ABSOLUTE pidl : pidls)
            {
                CoTaskMemFree(pidl);
            }
        });

        for (const auto& path : paths)
        {
            const DWORD attrs = GetFileAttributesW(path.c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES)
            {
                Logger::warn(L"PowerRenameUI: Skipping missing path '{}'", path);
                continue;
            }

            PIDLIST_ABSOLUTE pidl = nullptr;
            const HRESULT hr = SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr);
            if (SUCCEEDED(hr) && pidl != nullptr)
            {
                pidls.push_back(pidl);
            }
            else
            {
                Logger::warn(L"PowerRenameUI: SHParseDisplayName failed for '{}' (0x{:08X})", path, static_cast<unsigned int>(hr));
            }
        }

        if (pidls.empty())
        {
            return S_FALSE;
        }

        return SHCreateShellItemArrayFromIDLists(
            static_cast<UINT>(pidls.size()),
            const_cast<LPCITEMIDLIST*>(reinterpret_cast<PIDLIST_ABSOLUTE*>(pidls.data())),
            outArray);
    }

    void SyncInputPathsFromManager(AppState& state)
    {
        if (!state.manager)
        {
            return;
        }
        UINT count = 0;
        if (FAILED(state.manager->GetItemCount(&count)))
        {
            return;
        }

        std::vector<std::wstring> updated;
        for (UINT i = 0; i < count; ++i)
        {
            Microsoft::WRL::ComPtr<IPowerRenameItem> item;
            if (FAILED(state.manager->GetItemByIndex(i, &item)) || !item)
            {
                continue;
            }
            UINT depth = 0;
            if (SUCCEEDED(item->GetDepth(&depth)) && depth == 0)
            {
                wil::unique_cotaskmem_string path;
                if (SUCCEEDED(item->GetPath(&path)) && path.get() != nullptr && path.get()[0] != L'\0')
                {
                    updated.emplace_back(path.get());
                }
            }
        }
        state.inputPaths = std::move(updated);
    }

    void RebuildManagerWithPaths(AppState& state)
    {
        const DWORD savedFilter = state.filter;
        ShutdownManager(state);

        Microsoft::WRL::ComPtr<IPowerRenameManager> manager;
        HRESULT hr = CPowerRenameManager::s_CreateInstance(&manager);
        if (FAILED(hr) || !manager)
        {
            Logger::error("PowerRenameUI: CPowerRenameManager::s_CreateInstance failed: 0x{:08X}", static_cast<unsigned int>(hr));
            RefreshCountsAndValidation(state);
            return;
        }

        Microsoft::WRL::ComPtr<IPowerRenameItemFactory> itemFactory;
        hr = CPowerRenameItem::s_CreateInstance(nullptr, IID_PPV_ARGS(&itemFactory));
        if (FAILED(hr) || !itemFactory)
        {
            Logger::error("PowerRenameUI: CPowerRenameItem::s_CreateInstance failed: 0x{:08X}", static_cast<unsigned int>(hr));
            manager->Shutdown();
            RefreshCountsAndValidation(state);
            return;
        }
        manager->PutRenameItemFactory(itemFactory.Get());

        // Use GetRenameRegEx rather than PutRenameRegEx so CPowerRenameManager::_InitRegEx()
        // advises itself to the regex instance (PutRenameRegEx clears the advise cookie).
        Microsoft::WRL::ComPtr<IPowerRenameRegEx> regEx;
        hr = manager->GetRenameRegEx(&regEx);
        if (FAILED(hr) || !regEx)
        {
            Logger::error("PowerRenameUI: GetRenameRegEx failed: 0x{:08X}", static_cast<unsigned int>(hr));
            manager->Shutdown();
            RefreshCountsAndValidation(state);
            return;
        }

        Microsoft::WRL::ComPtr<PowerRenameEvents> events;
        events.Attach(new PowerRenameEvents(state.hwnd));
        DWORD cookie = 0;
        hr = manager->Advise(events.Get(), &cookie);
        if (FAILED(hr))
        {
            Logger::warn("PowerRenameUI: manager->Advise failed: 0x{:08X}", static_cast<unsigned int>(hr));
        }

        // CPowerRenameManager::Start() returns E_NOTIMPL in the current library; invoke per engine contract.
        (void)manager->Start();

        state.manager = manager;
        state.itemFactory = itemFactory;
        state.regEx = regEx;
        state.events = events;
        state.eventsCookie = cookie;

        if (!state.inputPaths.empty())
        {
            Microsoft::WRL::ComPtr<IShellItemArray> shellItems;
            hr = CreateShellItemArrayFromPaths(state.inputPaths, &shellItems);
            if (hr == S_OK && shellItems)
            {
                Microsoft::WRL::ComPtr<IEnumShellItems> enumShellItems;
                hr = shellItems->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&enumShellItems));
                if (SUCCEEDED(hr) && enumShellItems)
                {
                    Microsoft::WRL::ComPtr<IPowerRenameEnum> prEnum;
                    hr = CPowerRenameEnum::s_CreateInstance(nullptr, state.manager.Get(), IID_PPV_ARGS(&prEnum));
                    if (SUCCEEDED(hr) && prEnum)
                    {
                        hr = prEnum->Start(enumShellItems.Get());
                        if (FAILED(hr))
                        {
                            Logger::warn("PowerRenameUI: CPowerRenameEnum::Start failed: 0x{:08X}", static_cast<unsigned int>(hr));
                        }
                    }
                }
            }
        }

        if (savedFilter == PowerRenameFilters::ShouldRename)
        {
            DWORD currentFilter = PowerRenameFilters::None;
            if (SUCCEEDED(state.manager->GetFilter(&currentFilter)) && currentFilter != PowerRenameFilters::ShouldRename)
            {
                state.manager->SwitchFilter(0);
            }
        }

        state.manager->PutFlags(state.flags);
        const std::wstring replaceWide = Utf8ToWide(state.replaceBuf.data());
        const std::wstring searchWide = Utf8ToWide(state.searchBuf.data());
        state.regEx->PutReplaceTerm(replaceWide.c_str(), false);
        state.regexRunning = true;
        state.regEx->PutSearchTerm(searchWide.c_str(), true);

        RefreshCountsAndValidation(state);
    }

    void ApplySearchTerm(AppState& state)
    {
        if (!state.regEx)
        {
            return;
        }
        const std::wstring searchWide = Utf8ToWide(state.searchBuf.data());
        state.regexRunning = true;
        state.regEx->PutSearchTerm(searchWide.c_str(), false);
        bool valid = true;
        if (SUCCEEDED(state.regEx->GetSearchTermValid(&valid)))
        {
            state.searchTermValid = valid;
        }
        state.RequestFrames();
    }

    void ApplyReplaceTerm(AppState& state)
    {
        if (!state.regEx)
        {
            return;
        }
        const std::wstring replaceWide = Utf8ToWide(state.replaceBuf.data());
        state.regexRunning = true;
        state.regEx->PutReplaceTerm(replaceWide.c_str(), false);
        state.RequestFrames();
    }

    void ApplyFlags(AppState& state, DWORD newFlags)
    {
        if (newFlags == state.flags)
        {
            return;
        }
        state.flags = newFlags;
        if (state.manager)
        {
            state.regexRunning = true;
            state.manager->PutFlags(newFlags);
        }
        if (state.regEx)
        {
            bool valid = true;
            if (SUCCEEDED(state.regEx->GetSearchTermValid(&valid)))
            {
                state.searchTermValid = valid;
            }
        }
        state.RequestFrames();
    }

    std::vector<std::wstring> ShowOpenDialog(HWND owner, bool pickFolders)
    {
        std::vector<std::wstring> selected;
        Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) || !dialog)
        {
            return selected;
        }

        FILEOPENDIALOGOPTIONS options = 0;
        if (SUCCEEDED(dialog->GetOptions(&options)))
        {
            options |= FOS_ALLOWMULTISELECT | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM;
            if (pickFolders)
            {
                options |= FOS_PICKFOLDERS;
            }
            else
            {
                options |= FOS_FILEMUSTEXIST;
            }
            dialog->SetOptions(options);
        }

        dialog->SetTitle(pickFolders ? L"Add Folders" : L"Add Files");
        if (SUCCEEDED(dialog->Show(owner)))
        {
            Microsoft::WRL::ComPtr<IShellItemArray> results;
            if (SUCCEEDED(dialog->GetResults(&results)) && results)
            {
                DWORD count = 0;
                if (SUCCEEDED(results->GetCount(&count)))
                {
                    selected.reserve(count);
                    for (DWORD i = 0; i < count; ++i)
                    {
                        Microsoft::WRL::ComPtr<IShellItem> item;
                        if (SUCCEEDED(results->GetItemAt(i, &item)) && item)
                        {
                            wil::unique_cotaskmem_string path;
                            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path.get() != nullptr)
                            {
                                selected.emplace_back(path.get());
                            }
                        }
                    }
                }
            }
        }
        return selected;
    }

    void LaunchSettings(const AppState& state)
    {
        if (state.exeDirectory.empty())
        {
            return;
        }
        const std::filesystem::path exePath = std::filesystem::path(state.exeDirectory) / L"PowerToys.exe";
        std::wstring cmdLine = std::format(L"\"{}\" --open-settings=PowerRename", exePath.wstring());

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(
                exePath.c_str(),
                cmdLine.data(),
                nullptr,
                nullptr,
                FALSE,
                0,
                nullptr,
                state.exeDirectory.c_str(),
                &si,
                &pi))
        {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        else
        {
            Logger::warn(L"PowerRenameUI: Failed to launch '{}' (err={})", exePath.wstring(), GetLastError());
        }
    }

    void PersistWindowSizeIfNeeded(const AppState& state)
    {
        if (!state.persistState || state.hwnd == nullptr || !IsWindow(state.hwnd) || IsIconic(state.hwnd))
        {
            return;
        }
        RECT rc{};
        if (!GetWindowRect(state.hwnd, &rc))
        {
            return;
        }
        const auto [widthDip, heightDip] = PhysicalPixelsToDips(rc.right - rc.left, rc.bottom - rc.top, state.dpi);
        if (widthDip > 0 && heightDip > 0 &&
            (widthDip != state.lastLoadedWidthDip || heightDip != state.lastLoadedHeightDip))
        {
            LastRunSettingsInstance().UpdateLastWindowSize(widthDip, heightDip);
        }
    }

    void ExecuteRename(AppState& state, bool closeWindow)
    {
        if (!state.manager || !CanApply(state))
        {
            return;
        }

        const std::wstring searchWide = Utf8ToWide(state.searchBuf.data());
        const std::wstring replaceWide = Utf8ToWide(state.replaceBuf.data());

        if (state.persistState)
        {
            CSettingsInstance().SetFlags(state.flags);
            LastRunSettingsInstance().SetSearchText(searchWide);
            LastRunSettingsInstance().SetReplaceText(replaceWide);
        }

        if (state.mruEnabled)
        {
            if (state.searchMru && !searchWide.empty())
            {
                state.searchMru->AddMRUString(searchWide.c_str());
            }
            if (state.replaceMru && !replaceWide.empty())
            {
                state.replaceMru->AddMRUString(replaceWide.c_str());
            }
            RefreshMruCaches(state);
        }

        const HRESULT hr = state.manager->Rename(state.hwnd, closeWindow);
        state.renameInProgress = SUCCEEDED(hr);
        if (FAILED(hr))
        {
            Logger::warn("PowerRenameUI: manager->Rename failed: 0x{:08X}", static_cast<unsigned int>(hr));
        }
    }

    void ProcessDeferredActions(AppState& state)
    {
        if (state.pendingOpenSettings)
        {
            state.pendingOpenSettings = false;
            LaunchSettings(state);
        }

        if (state.pendingAddFiles)
        {
            state.pendingAddFiles = false;
            const auto added = ShowOpenDialog(state.hwnd, false);
            if (!added.empty())
            {
                AppendUniquePaths(state.inputPaths, added);
                RebuildManagerWithPaths(state);
            }
        }

        if (state.pendingAddFolder)
        {
            state.pendingAddFolder = false;
            const auto added = ShowOpenDialog(state.hwnd, true);
            if (!added.empty())
            {
                AppendUniquePaths(state.inputPaths, added);
                RebuildManagerWithPaths(state);
            }
        }

        if (!state.pendingDroppedPaths.empty())
        {
            std::vector<std::wstring> dropped;
            dropped.swap(state.pendingDroppedPaths);
            AppendUniquePaths(state.inputPaths, dropped);
            RebuildManagerWithPaths(state);
        }

        if (state.pendingClear)
        {
            state.pendingClear = false;
            state.inputPaths.clear();
            RebuildManagerWithPaths(state);
        }

        if (state.pendingSwitchFilter)
        {
            state.pendingSwitchFilter = false;
            if (state.manager)
            {
                state.manager->SwitchFilter(0);
            }
            RefreshCountsAndValidation(state);
        }

        if (state.pendingSelectAllAction)
        {
            state.pendingSelectAllAction = false;
            if (state.manager)
            {
                UINT count = 0;
                if (SUCCEEDED(state.manager->GetItemCount(&count)))
                {
                    for (UINT i = 0; i < count; ++i)
                    {
                        Microsoft::WRL::ComPtr<IPowerRenameItem> item;
                        if (SUCCEEDED(state.manager->GetItemByIndex(i, &item)) && item)
                        {
                            item->PutSelected(state.pendingSelectAllValue);
                        }
                    }
                }
            }
            RefreshCountsAndValidation(state);
        }

        if (state.pendingToggleItemAction)
        {
            state.pendingToggleItemAction = false;
            if (state.manager && state.pendingToggleItemId >= 0)
            {
                Microsoft::WRL::ComPtr<IPowerRenameItem> item;
                if (SUCCEEDED(state.manager->GetItemById(state.pendingToggleItemId, &item)) && item)
                {
                    item->PutSelected(state.pendingToggleItemValue);
                }
            }
            RefreshCountsAndValidation(state);
        }

        if (state.pendingRefreshCounts)
        {
            state.pendingRefreshCounts = false;
            RefreshCountsAndValidation(state);
        }

        if (state.pendingApply)
        {
            const bool closeAfter = state.pendingApplyClose;
            state.pendingApply = false;
            state.pendingApplyClose = false;
            ExecuteRename(state, closeAfter);
        }
    }

    void ApplyWindowChrome(HWND hwnd, bool darkMode) noexcept
    {
        const DWM_WINDOW_CORNER_PREFERENCE cornerPreference = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPreference, sizeof(cornerPreference));
        ThemeHelpers::SetImmersiveDarkMode(hwnd, darkMode);
    }

    void ApplyImGuiThemeAndScale(AppState& state)
    {
        state.palette = BuildPalette(state.darkMode);

        ImGuiStyle style;
        if (state.darkMode)
        {
            ImGui::StyleColorsDark(&style);
        }
        else
        {
            ImGui::StyleColorsLight(&style);
        }

        style.WindowBorderSize = 0.0f;
        style.WindowRounding = 0.0f;
        style.ChildRounding = 6.0f;
        style.ChildBorderSize = 1.0f;
        style.FrameRounding = 4.0f;
        style.GrabRounding = 4.0f;
        style.PopupRounding = 6.0f;
        style.PopupBorderSize = 1.0f;
        style.TabRounding = 4.0f;
        style.WindowPadding = ImVec2(12.0f, 12.0f);
        style.FramePadding = ImVec2(8.0f, 5.0f);
        style.ItemSpacing = ImVec2(8.0f, 7.0f);
        style.CellPadding = ImVec2(8.0f, 5.0f);
        style.ScrollbarSize = 11.0f;

        style.Colors[ImGuiCol_WindowBg] = state.palette.windowBg;
        style.Colors[ImGuiCol_ChildBg] = state.palette.cardBg;
        style.Colors[ImGuiCol_PopupBg] = state.palette.cardBg;
        style.Colors[ImGuiCol_Border] = state.palette.border;
        style.Colors[ImGuiCol_Text] = state.palette.textPrimary;
        style.Colors[ImGuiCol_TextDisabled] = state.palette.textSecondary;
        style.Colors[ImGuiCol_FrameBg] = state.palette.controlBg;
        style.Colors[ImGuiCol_FrameBgHovered] = state.palette.controlHover;
        style.Colors[ImGuiCol_FrameBgActive] = state.palette.controlActive;
        style.Colors[ImGuiCol_Button] = state.palette.controlBg;
        style.Colors[ImGuiCol_ButtonHovered] = state.palette.controlHover;
        style.Colors[ImGuiCol_ButtonActive] = state.palette.controlActive;
        style.Colors[ImGuiCol_CheckMark] = state.palette.accent;
        style.Colors[ImGuiCol_Header] = state.palette.controlBg;
        style.Colors[ImGuiCol_HeaderHovered] = state.palette.controlHover;
        style.Colors[ImGuiCol_HeaderActive] = state.palette.accent;
        style.Colors[ImGuiCol_Separator] = state.palette.border;
        style.Colors[ImGuiCol_TableHeaderBg] = state.palette.headerBg;
        style.Colors[ImGuiCol_TableBorderStrong] = state.palette.border;
        style.Colors[ImGuiCol_TableBorderLight] = state.palette.border;
        style.Colors[ImGuiCol_Tab] = state.palette.controlBg;
        style.Colors[ImGuiCol_TabHovered] = state.palette.controlHover;
        style.Colors[ImGuiCol_TabSelected] = state.palette.accent;

        const float scale = state.GetDpiScale();
        style.ScaleAllSizes(scale);
        style.FontScaleDpi = scale;

        ImGui::GetStyle() = style;
        state.pendingStyleUpdate = false;
    }

    void LoadAppFont()
    {
        ImGuiIO& io = ImGui::GetIO();
        constexpr const char* kSegoeUiPath = "C:\\Windows\\Fonts\\segoeui.ttf";
        const DWORD attrs = GetFileAttributesA(kSegoeUiPath);
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0)
        {
            if (io.Fonts->AddFontFromFileTTF(kSegoeUiPath, kBaseFontSize) != nullptr)
            {
                return;
            }
        }
        io.Fonts->AddFontDefault();
    }

    void CreateRenderTarget(AppState& state)
    {
        state.renderTargetView.reset();
        wil::com_ptr<ID3D11Texture2D> backBuffer;
        if (SUCCEEDED(state.swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), backBuffer.put_void())))
        {
            state.d3dDevice->CreateRenderTargetView(backBuffer.get(), nullptr, state.renderTargetView.put());
        }
    }

    bool CreateDeviceD3D(AppState& state)
    {
        RECT clientRect{};
        GetClientRect(state.hwnd, &clientRect);
        const UINT width = static_cast<UINT>(std::max<LONG>(1, clientRect.right - clientRect.left));
        const UINT height = static_cast<UINT>(std::max<LONG>(1, clientRect.bottom - clientRect.top));

        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferCount = 2;
        sd.BufferDesc.Width = width;
        sd.BufferDesc.Height = height;
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferDesc.RefreshRate.Numerator = 60;
        sd.BufferDesc.RefreshRate.Denominator = 1;
        sd.Flags = 0;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow = state.hwnd;
        sd.SampleDesc.Count = 1;
        sd.SampleDesc.Quality = 0;
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

        constexpr D3D_FEATURE_LEVEL kFeatureLevels[] = {
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_0,
        };
        D3D_FEATURE_LEVEL createdLevel = D3D_FEATURE_LEVEL_11_0;

        HRESULT hr = D3D11CreateDeviceAndSwapChain(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            0,
            kFeatureLevels,
            static_cast<UINT>(std::size(kFeatureLevels)),
            D3D11_SDK_VERSION,
            &sd,
            state.swapChain.put(),
            state.d3dDevice.put(),
            &createdLevel,
            state.d3dContext.put());
        if (FAILED(hr))
        {
            hr = D3D11CreateDeviceAndSwapChain(
                nullptr,
                D3D_DRIVER_TYPE_WARP,
                nullptr,
                0,
                kFeatureLevels,
                static_cast<UINT>(std::size(kFeatureLevels)),
                D3D11_SDK_VERSION,
                &sd,
                state.swapChain.put(),
                state.d3dDevice.put(),
                &createdLevel,
                state.d3dContext.put());
        }

        if (FAILED(hr))
        {
            Logger::error("PowerRenameUI: D3D11CreateDeviceAndSwapChain failed: 0x{:08X}", static_cast<unsigned int>(hr));
            return false;
        }

        CreateRenderTarget(state);
        return state.renderTargetView != nullptr;
    }

    void CleanupDeviceD3D(AppState& state) noexcept
    {
        state.renderTargetView.reset();
        state.swapChain.reset();
        state.d3dContext.reset();
        state.d3dDevice.reset();
    }

    const char* StatusTooltipText(PowerRenameItemRenameStatus status) noexcept
    {
        switch (status)
        {
        case PowerRenameItemRenameStatus::ItemNameTooLong:
            return "The resulting name exceeds the maximum allowed path or filename length.";
        case PowerRenameItemRenameStatus::ItemNameInvalidChar:
            return "The resulting name contains one or more invalid characters (\\ / : * ? \" < > |).";
        case PowerRenameItemRenameStatus::ItemNameAlreadyExists:
            return "Another item with the same name already exists in this location.";
        case PowerRenameItemRenameStatus::ItemUnavailable:
            return "This item cannot be renamed because it is unavailable or protected.";
        default:
            return nullptr;
        }
    }

    void DrawCheatSheetList(
        std::span<const PowerRenameUI::PatternEntry> entries,
        const ThemePalette& palette,
        std::array<char, kTermBufferSize>& targetBuf,
        bool& changed)
    {
        if (ImGui::BeginTable("CheatSheetTable", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
        {
            ImGui::TableSetupColumn("Code", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("Description", ImGuiTableColumnFlags_WidthStretch);

            for (size_t i = 0; i < entries.size(); ++i)
            {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(entries[i].code, false, ImGuiSelectableFlags_SpanAllColumns))
                {
                    AppendUtf8ToBuffer(targetBuf, entries[i].code);
                    changed = true;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::TableSetColumnIndex(1);
                ImGui::TextColored(palette.textSecondary, "%s", entries[i].description);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }

    bool DrawAccentButton(const char* label, const ThemePalette& palette, const ImVec2& size = ImVec2(0.0f, 0.0f))
    {
        ImGui::PushStyleColor(ImGuiCol_Button, palette.accent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, palette.accentHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, palette.accentActive);
        ImGui::PushStyleColor(ImGuiCol_Text, palette.accentText);
        const bool clicked = ImGui::Button(label, size);
        ImGui::PopStyleColor(4);
        return clicked;
    }

    void DrawFormattingToggleButton(
        AppState& state,
        const char* label,
        DWORD flagBit,
        const char* tooltip)
    {
        const bool active = (state.flags & flagBit) != 0;
        if (active)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, state.palette.accent);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, state.palette.accentHover);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, state.palette.accentActive);
            ImGui::PushStyleColor(ImGuiCol_Text, state.palette.accentText);
        }

        if (ImGui::Button(label))
        {
            DWORD newFlags = state.flags & ~kAllCasingFlags;
            if (!active)
            {
                newFlags |= flagBit;
            }
            ApplyFlags(state, newFlags);
        }

        if (active)
        {
            ImGui::PopStyleColor(4);
        }

        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        {
            ImGui::SetTooltip("%s", tooltip);
        }
    }

    void RenderLeftControlPane(AppState& state, float scale)
    {
        const ThemePalette& pal = state.palette;
        const ImGuiStyle& style = ImGui::GetStyle();
        const float buttonW = ImGui::GetFrameHeight();

        // --- Search for ---
        ImGui::TextUnformatted("Search for");
        const bool showSearchMru = state.mruEnabled && !state.searchMruCache.empty();
        const float searchExtraW = (buttonW + style.ItemSpacing.x) * (showSearchMru ? 2.0f : 1.0f);
        ImGui::SetNextItemWidth(std::max(80.0f * scale, ImGui::GetContentRegionAvail().x - searchExtraW));
        if (ImGui::InputText("##SearchFor", state.searchBuf.data(), state.searchBuf.size()))
        {
            ApplySearchTerm(state);
        }
        if (showSearchMru)
        {
            ImGui::SameLine();
            if (ImGui::Button("v##SearchMRU", ImVec2(buttonW, 0.0f)))
            {
                ImGui::OpenPopup("SearchMRUPopup");
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            {
                ImGui::SetTooltip("Search history");
            }
            if (ImGui::BeginPopup("SearchMRUPopup"))
            {
                for (size_t i = 0; i < state.searchMruCache.size(); ++i)
                {
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(state.searchMruCache[i].c_str()))
                    {
                        CopyUtf8ToBuffer(state.searchBuf, state.searchMruCache[i]);
                        ApplySearchTerm(state);
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::PopID();
                }
                ImGui::EndPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("?##RegexHelp", ImVec2(buttonW, 0.0f)))
        {
            ImGui::OpenPopup("RegexCheatSheetPopup");
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        {
            ImGui::SetTooltip("Regular expression cheat sheet");
        }
        ImGui::SetNextWindowSize(ImVec2(320.0f * scale, 0.0f), ImGuiCond_Appearing);
        if (ImGui::BeginPopup("RegexCheatSheetPopup"))
        {
            ImGui::TextUnformatted("Regular expressions");
            ImGui::Separator();
            bool inserted = false;
            DrawCheatSheetList(PowerRenameUI::kRegexCheatSheet, pal, state.searchBuf, inserted);
            if (inserted)
            {
                ApplySearchTerm(state);
            }
            ImGui::EndPopup();
        }

        // Inline invalid-regex warning banner.
        if ((state.flags & PowerRenameFlags::UseRegularExpressions) != 0 && !state.searchTermValid)
        {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.warningBg);
            ImGui::PushStyleColor(ImGuiCol_Text, pal.warningText);
            if (ImGui::BeginChild("InvalidRegexBanner", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
            {
                ImGui::TextWrapped("Invalid regular expression syntax. Check the search pattern before applying.");
            }
            ImGui::EndChild();
            ImGui::PopStyleColor(2);
        }

        ImGui::Spacing();

        // --- Replace with ---
        ImGui::TextUnformatted("Replace with");
        const bool showReplaceMru = state.mruEnabled && !state.replaceMruCache.empty();
        const float replaceExtraW = (buttonW + style.ItemSpacing.x) * (showReplaceMru ? 2.0f : 1.0f);
        ImGui::SetNextItemWidth(std::max(80.0f * scale, ImGui::GetContentRegionAvail().x - replaceExtraW));
        if (ImGui::InputText("##ReplaceWith", state.replaceBuf.data(), state.replaceBuf.size()))
        {
            ApplyReplaceTerm(state);
        }
        if (showReplaceMru)
        {
            ImGui::SameLine();
            if (ImGui::Button("v##ReplaceMRU", ImVec2(buttonW, 0.0f)))
            {
                ImGui::OpenPopup("ReplaceMRUPopup");
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            {
                ImGui::SetTooltip("Replace history");
            }
            if (ImGui::BeginPopup("ReplaceMRUPopup"))
            {
                for (size_t i = 0; i < state.replaceMruCache.size(); ++i)
                {
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(state.replaceMruCache[i].c_str()))
                    {
                        CopyUtf8ToBuffer(state.replaceBuf, state.replaceMruCache[i]);
                        ApplyReplaceTerm(state);
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::PopID();
                }
                ImGui::EndPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("?##ReplaceHelp", ImVec2(buttonW, 0.0f)))
        {
            ImGui::OpenPopup("ReplaceCheatSheetPopup");
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        {
            ImGui::SetTooltip("Replacement pattern cheat sheet");
        }
        ImGui::SetNextWindowSize(ImVec2(400.0f * scale, 340.0f * scale), ImGuiCond_Appearing);
        if (ImGui::BeginPopup("ReplaceCheatSheetPopup"))
        {
            bool inserted = false;
            if (ImGui::BeginTabBar("ReplaceCheatTabs"))
            {
                if (ImGui::BeginTabItem("Date/Time"))
                {
                    if (ImGui::BeginChild("DateTimeTabScroll", ImVec2(0.0f, 0.0f)))
                    {
                        DrawCheatSheetList(PowerRenameUI::kDateTimeCheatSheet, pal, state.replaceBuf, inserted);
                    }
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Counter"))
                {
                    if (ImGui::BeginChild("CounterTabScroll", ImVec2(0.0f, 0.0f)))
                    {
                        DrawCheatSheetList(PowerRenameUI::kCounterCheatSheet, pal, state.replaceBuf, inserted);
                    }
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Random"))
                {
                    if (ImGui::BeginChild("RandomTabScroll", ImVec2(0.0f, 0.0f)))
                    {
                        DrawCheatSheetList(PowerRenameUI::kRandomCheatSheet, pal, state.replaceBuf, inserted);
                    }
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Metadata"))
                {
                    const bool isXmp = (state.flags & PowerRenameFlags::MetadataSourceXMP) != 0;
                    const auto& patterns = isXmp ? state.xmpPatternsCache : state.exifPatternsCache;
                    ImGui::TextColored(pal.textSecondary, "Source: %s", isXmp ? "XMP" : "EXIF");
                    ImGui::Separator();
                    if (ImGui::BeginChild("MetadataTabScroll", ImVec2(0.0f, 0.0f)))
                    {
                        for (size_t i = 0; i < patterns.size(); ++i)
                        {
                            ImGui::PushID(static_cast<int>(i));
                            if (ImGui::Selectable(patterns[i].c_str()))
                            {
                                AppendUtf8ToBuffer(state.replaceBuf, patterns[i]);
                                inserted = true;
                                ImGui::CloseCurrentPopup();
                            }
                            ImGui::PopID();
                        }
                    }
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
            if (inserted)
            {
                ApplyReplaceTerm(state);
            }
            ImGui::EndPopup();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // --- Search options ---
        bool useRegex = (state.flags & PowerRenameFlags::UseRegularExpressions) != 0;
        if (ImGui::Checkbox("Use regular expressions", &useRegex))
        {
            ApplyFlags(state, useRegex ? (state.flags | PowerRenameFlags::UseRegularExpressions)
                                       : (state.flags & ~PowerRenameFlags::UseRegularExpressions));
        }

        bool matchAll = (state.flags & PowerRenameFlags::MatchAllOccurrences) != 0;
        if (ImGui::Checkbox("Match all occurrences", &matchAll))
        {
            ApplyFlags(state, matchAll ? (state.flags | PowerRenameFlags::MatchAllOccurrences)
                                       : (state.flags & ~PowerRenameFlags::MatchAllOccurrences));
        }

        bool caseSensitive = (state.flags & PowerRenameFlags::CaseSensitive) != 0;
        if (ImGui::Checkbox("Case sensitive", &caseSensitive))
        {
            ApplyFlags(state, caseSensitive ? (state.flags | PowerRenameFlags::CaseSensitive)
                                            : (state.flags & ~PowerRenameFlags::CaseSensitive));
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // --- Apply to ---
        ImGui::TextUnformatted("Apply to");
        int applyToIdx = 0;
        if ((state.flags & PowerRenameFlags::NameOnly) != 0)
        {
            applyToIdx = 1;
        }
        else if ((state.flags & PowerRenameFlags::ExtensionOnly) != 0)
        {
            applyToIdx = 2;
        }
        constexpr const char* kApplyToItems[] = {
            "Filename + extension",
            "Filename only",
            "Extension only",
        };
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##ApplyTo", &applyToIdx, kApplyToItems, static_cast<int>(std::size(kApplyToItems))))
        {
            DWORD newFlags = state.flags & ~kAllApplyToFlags;
            if (applyToIdx == 1)
            {
                newFlags |= PowerRenameFlags::NameOnly;
            }
            else if (applyToIdx == 2)
            {
                newFlags |= PowerRenameFlags::ExtensionOnly;
            }
            ApplyFlags(state, newFlags);
        }

        ImGui::Spacing();

        // --- Include toggles ---
        ImGui::TextUnformatted("Include");
        bool includeFiles = (state.flags & PowerRenameFlags::ExcludeFiles) == 0;
        if (ImGui::Checkbox("Files", &includeFiles))
        {
            ApplyFlags(state, includeFiles ? (state.flags & ~PowerRenameFlags::ExcludeFiles)
                                           : (state.flags | PowerRenameFlags::ExcludeFiles));
        }
        ImGui::SameLine();
        bool includeFolders = (state.flags & PowerRenameFlags::ExcludeFolders) == 0;
        if (ImGui::Checkbox("Folders", &includeFolders))
        {
            ApplyFlags(state, includeFolders ? (state.flags & ~PowerRenameFlags::ExcludeFolders)
                                             : (state.flags | PowerRenameFlags::ExcludeFolders));
        }
        ImGui::SameLine();
        bool includeSubfolders = (state.flags & PowerRenameFlags::ExcludeSubfolders) == 0;
        if (ImGui::Checkbox("Subfolders", &includeSubfolders))
        {
            ApplyFlags(state, includeSubfolders ? (state.flags & ~PowerRenameFlags::ExcludeSubfolders)
                                                : (state.flags | PowerRenameFlags::ExcludeSubfolders));
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // --- Text formatting ---
        ImGui::TextUnformatted("Text formatting");
        DrawFormattingToggleButton(state, "aa", PowerRenameFlags::Lowercase, "Lowercase");
        ImGui::SameLine();
        DrawFormattingToggleButton(state, "AA", PowerRenameFlags::Uppercase, "Uppercase");
        ImGui::SameLine();
        DrawFormattingToggleButton(state, "Aa", PowerRenameFlags::TitleCase, "Title case");
        ImGui::SameLine();
        DrawFormattingToggleButton(state, "Aa Aa", PowerRenameFlags::Capitalized, "Capitalize each word");
        ImGui::SameLine();
        DrawFormattingToggleButton(state, "Aa.", PowerRenameFlags::SentenceCase, "Sentence case");

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // --- Enumerate / Randomize ---
        bool enumerateItems = (state.flags & PowerRenameFlags::EnumerateItems) != 0;
        if (ImGui::Checkbox("Enumerate items", &enumerateItems))
        {
            ApplyFlags(state, enumerateItems ? (state.flags | PowerRenameFlags::EnumerateItems)
                                             : (state.flags & ~PowerRenameFlags::EnumerateItems));
        }
        bool randomizeItems = (state.flags & PowerRenameFlags::RandomizeItems) != 0;
        if (ImGui::Checkbox("Randomize items", &randomizeItems))
        {
            ApplyFlags(state, randomizeItems ? (state.flags | PowerRenameFlags::RandomizeItems)
                                             : (state.flags & ~PowerRenameFlags::RandomizeItems));
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // --- File time ---
        ImGui::TextUnformatted("File time");
        int fileTimeIdx = 0;
        if ((state.flags & PowerRenameFlags::ModificationTime) != 0)
        {
            fileTimeIdx = 1;
        }
        else if ((state.flags & PowerRenameFlags::AccessTime) != 0)
        {
            fileTimeIdx = 2;
        }
        constexpr const char* kFileTimeItems[] = {
            "Creation",
            "Modified",
            "Accessed",
        };
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##FileTime", &fileTimeIdx, kFileTimeItems, static_cast<int>(std::size(kFileTimeItems))))
        {
            DWORD newFlags = state.flags & ~kAllFileTimeFlags;
            if (fileTimeIdx == 0)
            {
                newFlags |= PowerRenameFlags::CreationTime;
            }
            else if (fileTimeIdx == 1)
            {
                newFlags |= PowerRenameFlags::ModificationTime;
            }
            else
            {
                newFlags |= PowerRenameFlags::AccessTime;
            }
            ApplyFlags(state, newFlags);
        }

        ImGui::Spacing();

        // --- Metadata source ---
        ImGui::TextUnformatted("Metadata source");
        int metadataIdx = (state.flags & PowerRenameFlags::MetadataSourceXMP) != 0 ? 1 : 0;
        constexpr const char* kMetadataItems[] = {
            "EXIF",
            "XMP",
        };
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##MetadataSource", &metadataIdx, kMetadataItems, static_cast<int>(std::size(kMetadataItems))))
        {
            DWORD newFlags = state.flags & ~kAllMetadataSourceFlags;
            newFlags |= (metadataIdx == 1) ? PowerRenameFlags::MetadataSourceXMP : PowerRenameFlags::MetadataSourceEXIF;
            ApplyFlags(state, newFlags);
        }
    }

    void RenderRightPreviewPane(AppState& state, float scale)
    {
        const ThemePalette& pal = state.palette;

        // --- Header row ---
        const bool allSelected = state.totalCount > 0 && state.selectedCount == state.totalCount;
        const bool mixedSelected = state.selectedCount > 0 && state.selectedCount < state.totalCount;
        bool selectAllVal = allSelected;

        ImGui::BeginDisabled(state.totalCount == 0);
        if (ImGui::Checkbox("##SelectAll", &selectAllVal))
        {
            state.pendingSelectAllAction = true;
            state.pendingSelectAllValue = mixedSelected ? true : selectAllVal;
        }
        if (mixedSelected)
        {
            const ImVec2 cbMin = ImGui::GetItemRectMin();
            const ImVec2 cbMax = ImGui::GetItemRectMax();
            const float padX = std::max(3.0f * scale, (cbMax.x - cbMin.x) * 0.24f);
            const float midY = (cbMin.y + cbMax.y) * 0.5f;
            const float halfH = std::max(1.0f, 1.2f * scale);
            ImGui::GetWindowDrawList()->AddRectFilled(
                ImVec2(cbMin.x + padX, midY - halfH),
                ImVec2(cbMax.x - padX, midY + halfH),
                ImGui::GetColorU32(pal.accent));
        }
        ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Original (%u)", state.totalCount);
        ImGui::SameLine(0.0f, 16.0f * scale);
        ImGui::TextColored(state.renamingCount > 0 ? pal.accent : pal.textSecondary, "Renamed (%u)", state.renamingCount);

        const bool onlyRenamed = state.filter == PowerRenameFilters::ShouldRename;
        const char* filterLabel = onlyRenamed ? "Only Renamed" : "Show All";
        const float filterBtnWidth = ImGui::CalcTextSize("Only Renamed").x + ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f * scale;
        const float targetX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - filterBtnWidth;
        if (targetX > ImGui::GetCursorPosX())
        {
            ImGui::SameLine();
            ImGui::SetCursorPosX(targetX);
        }
        if (onlyRenamed)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, pal.accent);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.accentHover);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, pal.accentActive);
            ImGui::PushStyleColor(ImGuiCol_Text, pal.accentText);
        }
        if (ImGui::Button(filterLabel, ImVec2(filterBtnWidth, 0.0f)))
        {
            state.pendingSwitchFilter = true;
        }
        if (onlyRenamed)
        {
            ImGui::PopStyleColor(4);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        {
            ImGui::SetTooltip("Toggle between showing all items and only items to be renamed");
        }

        ImGui::Spacing();

        // --- Table with ImGuiListClipper ---
        constexpr ImGuiTableFlags kTableFlags =
            ImGuiTableFlags_Resizable |
            ImGuiTableFlags_Borders |
            ImGuiTableFlags_RowBg |
            ImGuiTableFlags_ScrollY;

        if (state.totalCount == 0)
        {
            if (ImGui::BeginChild("EmptyPreviewArea", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders))
            {
                const char* msg = "Drop files or folders here, or use Add Files... / Add Folder... below.";
                const ImVec2 avail = ImGui::GetContentRegionAvail();
                const ImVec2 textSize = ImGui::CalcTextSize(msg);
                ImGui::SetCursorPos(ImVec2(
                    std::max(0.0f, (avail.x - textSize.x) * 0.5f),
                    std::max(0.0f, (avail.y - textSize.y) * 0.5f)));
                ImGui::TextColored(pal.textSecondary, "%s", msg);
            }
            ImGui::EndChild();
            return;
        }

        if (ImGui::BeginTable("PreviewTable", 2, kTableFlags, ImVec2(0.0f, 0.0f)))
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Original", ImGuiTableColumnFlags_WidthStretch, 0.5f);
            ImGui::TableSetupColumn("Renamed", ImGuiTableColumnFlags_WidthStretch, 0.5f);
            ImGui::TableHeadersRow();

            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(state.visibleCount));
            while (clipper.Step())
            {
                for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
                {
                    if (!state.manager)
                    {
                        break;
                    }
                    Microsoft::WRL::ComPtr<IPowerRenameItem> item;
                    if (FAILED(state.manager->GetVisibleItemByIndex(static_cast<UINT>(row), &item)) || !item)
                    {
                        continue;
                    }

                    int id = -1;
                    UINT depth = 0;
                    bool isFolder = false;
                    bool selected = false;
                    bool shouldRename = false;
                    PowerRenameItemRenameStatus status = PowerRenameItemRenameStatus::Init;
                    wil::unique_cotaskmem_string origWide;
                    wil::unique_cotaskmem_string newWide;

                    item->GetId(&id);
                    item->GetDepth(&depth);
                    item->GetIsFolder(&isFolder);
                    item->GetSelected(&selected);
                    item->GetStatus(&status);
                    item->ShouldRenameItem(state.flags, &shouldRename);
                    item->GetOriginalName(&origWide);
                    item->GetNewName(&newWide);

                    const std::string origUtf8 = origWide.get() ? WideToUtf8(origWide.get()) : std::string{};
                    const std::string newUtf8 = newWide.get() ? WideToUtf8(newWide.get()) : std::string{};

                    ImGui::TableNextRow();
                    ImGui::PushID(id >= 0 ? id : row);

                    // Column 0: Original
                    ImGui::TableSetColumnIndex(0);
                    const float indentPx = static_cast<float>(depth) * 14.0f * scale;
                    if (indentPx > 0.0f)
                    {
                        ImGui::Indent(indentPx);
                    }
                    if (ImGui::Checkbox("##RowSel", &selected))
                    {
                        state.pendingToggleItemAction = true;
                        state.pendingToggleItemId = id;
                        state.pendingToggleItemValue = selected;
                    }
                    ImGui::SameLine();

                    const ImVec4 badgeBg = isFolder ? pal.dirBadgeBg : pal.fileBadgeBg;
                    const ImVec4 badgeFg = (!state.darkMode && !isFolder) ? pal.badgeText : ImVec4(0.95f, 0.96f, 0.99f, 1.0f);
                    ImGui::PushStyleColor(ImGuiCol_Button, badgeBg);
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, badgeBg);
                    ImGui::PushStyleColor(ImGuiCol_ButtonActive, badgeBg);
                    ImGui::PushStyleColor(ImGuiCol_Text, badgeFg);
                    ImGui::SmallButton(isFolder ? "[DIR]" : "[FILE]");
                    ImGui::PopStyleColor(4);
                    ImGui::SameLine();

                    ImGui::TextUnformatted(origUtf8.c_str());
                    if (indentPx > 0.0f)
                    {
                        ImGui::Unindent(indentPx);
                    }

                    // Column 1: Renamed
                    ImGui::TableSetColumnIndex(1);
                    const char* tooltip = StatusTooltipText(status);
                    const bool isErrorStatus = tooltip != nullptr;
                    const std::string& displayRenamed = !newUtf8.empty() ? newUtf8 : origUtf8;

                    if (isErrorStatus)
                    {
                        ImGui::TextColored(pal.errorText, "%s", displayRenamed.c_str());
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                        {
                            ImGui::SetTooltip("%s", tooltip);
                        }
                    }
                    else if (shouldRename)
                    {
                        ImGui::TextColored(pal.accent, "%s", displayRenamed.c_str());
                    }
                    else
                    {
                        ImGui::TextColored(pal.textSecondary, "%s", displayRenamed.c_str());
                    }

                    ImGui::PopID();
                }
            }
            clipper.End();
            ImGui::EndTable();
        }
    }

    void RenderUi(AppState& state)
    {
        const ImGuiIO& io = ImGui::GetIO();
        const ImGuiStyle& style = ImGui::GetStyle();
        const float scale = state.GetDpiScale();

        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(io.DisplaySize);
        constexpr ImGuiWindowFlags kRootFlags =
            ImGuiWindowFlags_NoDecoration |
            ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoBringToFrontOnFocus |
            ImGuiWindowFlags_NoNavFocus;

        if (!ImGui::Begin("PowerRenameRoot", nullptr, kRootFlags))
        {
            ImGui::End();
            return;
        }

        const float footerHeight = ImGui::GetFrameHeight() + style.ItemSpacing.y * 2.0f + 2.0f * scale;
        const float contentHeight = std::max(120.0f * scale, ImGui::GetContentRegionAvail().y - footerHeight);
        const float leftWidth = std::min(kLeftPaneLogicalWidth * scale, ImGui::GetContentRegionAvail().x * 0.48f);

        if (ImGui::BeginChild("LeftControls", ImVec2(leftWidth, contentHeight), ImGuiChildFlags_Borders))
        {
            RenderLeftControlPane(state, scale);
        }
        ImGui::EndChild();

        ImGui::SameLine();

        if (ImGui::BeginChild("RightPreview", ImVec2(0.0f, contentHeight), ImGuiChildFlags_None))
        {
            RenderRightPreviewPane(state, scale);
        }
        ImGui::EndChild();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // --- Footer Bar ---
        if (ImGui::Button("Add Files..."))
        {
            state.pendingAddFiles = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Add Folder..."))
        {
            state.pendingAddFolder = true;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(state.totalCount == 0 && state.inputPaths.empty());
        if (ImGui::Button("Clear"))
        {
            state.pendingClear = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Settings"))
        {
            state.pendingOpenSettings = true;
        }

        const bool canApply = CanApply(state);
        const float applyW = ImGui::CalcTextSize("Apply").x + style.FramePadding.x * 2.0f + 16.0f * scale;
        const float applyCloseW = ImGui::CalcTextSize("Apply & Close").x + style.FramePadding.x * 2.0f + 16.0f * scale;
        const float rightGroupW = applyW + style.ItemSpacing.x + applyCloseW;
        const float rightX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - rightGroupW;
        if (rightX > ImGui::GetCursorPosX())
        {
            ImGui::SameLine();
            ImGui::SetCursorPosX(rightX);
        }
        else
        {
            ImGui::SameLine();
        }

        ImGui::BeginDisabled(!canApply);
        if (ImGui::Button("Apply", ImVec2(applyW, 0.0f)))
        {
            state.pendingApply = true;
            state.pendingApplyClose = false;
        }
        ImGui::SameLine();
        if (DrawAccentButton("Apply & Close", state.palette, ImVec2(applyCloseW, 0.0f)))
        {
            state.pendingApply = true;
            state.pendingApplyClose = true;
        }
        ImGui::EndDisabled();

        ImGui::End();
    }

    LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == WM_NCCREATE)
        {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        }

        auto* state = reinterpret_cast<AppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (state == nullptr)
        {
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam))
        {
            state->RequestFrames();
            return 1;
        }

        switch (msg)
        {
        case WM_GETMINMAXINFO:
        {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            const float scale = state->GetDpiScale();
            mmi->ptMinTrackSize.x = static_cast<LONG>(std::lround(static_cast<float>(kMinLogicalWidth) * scale));
            mmi->ptMinTrackSize.y = static_cast<LONG>(std::lround(static_cast<float>(kMinLogicalHeight) * scale));
            return 0;
        }

        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED)
            {
                state->pendingResizeWidth = LOWORD(lParam);
                state->pendingResizeHeight = HIWORD(lParam);
                state->RequestFrames();
            }
            return 0;

        case WM_DPICHANGED:
        {
            state->dpi = HIWORD(wParam);
            state->pendingStyleUpdate = true;
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested != nullptr)
            {
                SetWindowPos(
                    hwnd,
                    nullptr,
                    suggested->left,
                    suggested->top,
                    suggested->right - suggested->left,
                    suggested->bottom - suggested->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            state->RequestFrames();
            return 0;
        }

        case WM_SETTINGCHANGE:
        {
            const bool newDark = WindowsColors::is_dark_mode();
            if (newDark != state->darkMode)
            {
                state->darkMode = newDark;
                ApplyWindowChrome(hwnd, state->darkMode);
            }
            state->pendingStyleUpdate = true;
            state->RequestFrames();
            return 0;
        }

        case WM_DROPFILES:
        {
            HDROP hDrop = reinterpret_cast<HDROP>(wParam);
            const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < count; ++i)
            {
                const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                if (len > 0)
                {
                    std::wstring path(len, L'\0');
                    if (DragQueryFileW(hDrop, i, path.data(), len + 1) > 0)
                    {
                        state->pendingDroppedPaths.push_back(std::move(path));
                    }
                }
            }
            DragFinish(hDrop);
            state->RequestFrames();
            return 0;
        }

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE)
            {
                if (ImGui::GetCurrentContext() == nullptr || !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
                {
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    return 0;
                }
            }
            else if (wParam == VK_RETURN && (GetKeyState(VK_CONTROL) & 0x8000) != 0)
            {
                if (CanApply(*state))
                {
                    state->pendingApply = true;
                    state->pendingApplyClose = false;
                    state->RequestFrames();
                    return 0;
                }
            }
            state->RequestFrames();
            break;

        case WM_MOUSEMOVE:
        case WM_MOUSEWHEEL:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_CHAR:
            state->RequestFrames();
            break;

        case WM_APP_REGEX_COMPLETED:
            state->regexRunning = false;
            state->pendingRefreshCounts = true;
            state->RequestFrames();
            return 0;

        case WM_APP_RENAME_COMPLETED:
            state->renameInProgress = false;
            if (wParam != 0 || state->runnerExited)
            {
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            }
            else
            {
                SyncInputPathsFromManager(*state);
                if (state->regEx)
                {
                    const std::wstring searchWide = Utf8ToWide(state->searchBuf.data());
                    state->regexRunning = true;
                    state->regEx->PutSearchTerm(searchWide.c_str(), true);
                }
                state->pendingRefreshCounts = true;
            }
            state->RequestFrames();
            return 0;

        case WM_CLOSE:
            PersistWindowSizeIfNeeded(*state);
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
}

namespace
{
    // Opens the PowerToys.exe that lives next to this exe (our install, not another PowerToys),
    // for SYNCHRONIZE so its exit can be waited on. Returns null when the runner isn't running.
    wil::unique_handle OpenSiblingRunnerProcess(const std::wstring& exeDirectory)
    {
        const std::filesystem::path expected = std::filesystem::path(exeDirectory) / kRunnerExeName;

        wil::unique_handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
        if (!snapshot || snapshot.get() == INVALID_HANDLE_VALUE)
        {
            snapshot.release();
            return {};
        }

        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        for (BOOL ok = Process32FirstW(snapshot.get(), &entry); ok; ok = Process32NextW(snapshot.get(), &entry))
        {
            if (_wcsicmp(entry.szExeFile, kRunnerExeName) != 0)
            {
                continue;
            }

            wil::unique_handle process(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID));
            if (!process)
            {
                continue;
            }

            std::wstring imagePath(MAX_PATH, L'\0');
            DWORD size = static_cast<DWORD>(imagePath.size());
            while (!QueryFullProcessImageNameW(process.get(), 0, imagePath.data(), &size))
            {
                if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || imagePath.size() >= 32768)
                {
                    size = 0;
                    break;
                }
                imagePath.resize(imagePath.size() * 2);
                size = static_cast<DWORD>(imagePath.size());
            }
            imagePath.resize(size);

            std::error_code ec;
            if (!imagePath.empty() && std::filesystem::equivalent(imagePath, expected, ec))
            {
                return process;
            }
        }
        return {};
    }

    // Called when the runner process handle is signaled. Waits for an in-flight rename to finish
    // (WM_APP_RENAME_COMPLETED closes the window) so files are never left half-renamed.
    void OnRunnerExited(AppState& state)
    {
        if (state.runnerExited)
        {
            return;
        }
        state.runnerExited = true;
        state.runnerProcess.reset();
        Logger::info("PowerRenameUI: PowerToys.exe exited; closing.");
        if (!state.renameInProgress && state.hwnd != nullptr)
        {
            PostMessageW(state.hwnd, WM_CLOSE, 0, 0);
        }
    }
}

int WINAPI wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int)
{
    g_hostHInst = hInstance;
    DPIAware::EnableDPIAwarenessForThisProcess();

    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const auto comCleanup = wil::scope_exit([comHr]() noexcept {
        if (SUCCEEDED(comHr))
        {
            CoUninitialize();
        }
    });
    if (FAILED(comHr))
    {
        return 1;
    }

    LoggerHelpers::init_logger(L"PowerRename", L"", LogSettings::powerRenameLoggerName);

    if (powertoys_gpo::getConfiguredPowerRenameEnabledValue() == powertoys_gpo::gpo_rule_configured_disabled)
    {
        Logger::warn("PowerRenameUI: Disabled by Group Policy; exiting.");
        return 0;
    }

    // Scope AppState inside a block so all COM objects are released before CoUninitialize().
    int exitCode = 0;
    {
        AppState state;
        state.hInstance = hInstance;
        state.exeDirectory = get_module_folderpath();
        state.persistState = CSettingsInstance().GetPersistState();
        state.mruEnabled = CSettingsInstance().GetMRUEnabled();
        state.darkMode = WindowsColors::is_dark_mode();
        LoadMetadataPatternCaches(state);

        if (state.persistState)
        {
            state.flags = static_cast<DWORD>(CSettingsInstance().GetFlags());
            CopyUtf8ToBuffer(state.searchBuf, WideToUtf8(LastRunSettingsInstance().GetSearchText()));
            CopyUtf8ToBuffer(state.replaceBuf, WideToUtf8(LastRunSettingsInstance().GetReplaceText()));
        }
        else
        {
            state.flags = kDefaultUnpersistedFlags;
        }

        if (state.mruEnabled)
        {
            (void)CPowerRenameMRU::CPowerRenameMRUSearch_CreateInstance(&state.searchMru);
            (void)CPowerRenameMRU::CPowerRenameMRUReplace_CreateInstance(&state.replaceMru);
            RefreshMruCaches(state);
        }

        state.inputPaths = GatherStartupInputPaths();

        // Compute initial centered DIP window rect on the monitor under the cursor.
        POINT cursorPt{};
        GetCursorPos(&cursorPt);
        HMONITOR hMon = MonitorFromPoint(cursorPt, MONITOR_DEFAULTTONEAREST);
        UINT initialDpi = DPIAware::DEFAULT_DPI;
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (hMon == nullptr || !GetMonitorInfoW(hMon, &mi))
        {
            mi.rcWork = RECT{ 0, 0, 1920, 1040 };
        }
        else
        {
            DPIAware::GetScreenDPIForMonitor(hMon, initialDpi);
        }
        state.dpi = initialDpi;

        const auto [savedWidthDip, savedHeightDip] = LastRunSettingsInstance().GetLastWindowSize();
        state.lastLoadedWidthDip = savedWidthDip;
        state.lastLoadedHeightDip = savedHeightDip;
        const WindowRect rect = CalculateCenteredWindowRect(
            savedWidthDip,
            savedHeightDip,
            initialDpi,
            mi.rcWork.left,
            mi.rcWork.top,
            mi.rcWork.right - mi.rcWork.left,
            mi.rcWork.bottom - mi.rcWork.top);

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_CLASSDC;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInstance;
        wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_POWERRENAME));
        wc.hIconSm = wc.hIcon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kWindowClassName;
        if (RegisterClassExW(&wc) == 0)
        {
            Logger::error("PowerRenameUI: RegisterClassExW failed: {}", GetLastError());
            exitCode = 1;
        }
        else
        {
            HWND hwnd = CreateWindowExW(
                0,
                kWindowClassName,
                kWindowTitle,
                WS_OVERLAPPEDWINDOW,
                rect.x,
                rect.y,
                rect.width,
                rect.height,
                nullptr,
                nullptr,
                hInstance,
                &state);
            if (hwnd == nullptr)
            {
                Logger::error("PowerRenameUI: CreateWindowExW failed: {}", GetLastError());
                UnregisterClassW(kWindowClassName, hInstance);
                exitCode = 1;
            }
            else
            {
                state.hwnd = hwnd;
                DPIAware::GetScreenDPIForWindow(hwnd, state.dpi);
                ApplyWindowChrome(hwnd, state.darkMode);
                DragAcceptFiles(hwnd, TRUE);

                if (!CreateDeviceD3D(state))
                {
                    CleanupDeviceD3D(state);
                    DestroyWindow(hwnd);
                    UnregisterClassW(kWindowClassName, hInstance);
                    exitCode = 1;
                }
                else
                {
                    IMGUI_CHECKVERSION();
                    ImGui::CreateContext();
                    ImGuiIO& io = ImGui::GetIO();
                    io.IniFilename = nullptr;
                    io.LogFilename = nullptr;
                    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

                    LoadAppFont();
                    ApplyImGuiThemeAndScale(state);

                    ImGui_ImplWin32_Init(hwnd);
                    ImGui_ImplDX11_Init(state.d3dDevice.get(), state.d3dContext.get());

                    RebuildManagerWithPaths(state);

                    ShowWindow(hwnd, SW_SHOW);
                    UpdateWindow(hwnd);

                    state.runnerProcess = OpenSiblingRunnerProcess(state.exeDirectory);
                    if (!state.runnerProcess)
                    {
                        Logger::info("PowerRenameUI: PowerToys.exe not running; not tied to runner lifetime.");
                    }

                    bool done = false;
                    while (!done)
                    {
                        MSG msg{};
                        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                        {
                            TranslateMessage(&msg);
                            DispatchMessageW(&msg);
                            if (msg.message == WM_QUIT)
                            {
                                done = true;
                            }
                        }
                        if (done)
                        {
                            break;
                        }

                        if (state.runnerProcess && WaitForSingleObject(state.runnerProcess.get(), 0) == WAIT_OBJECT_0)
                        {
                            OnRunnerExited(state);
                            continue;
                        }

                        if (state.occluded || state.activeFrames <= 0)
                        {
                            const DWORD waitMs = state.occluded ? 100U : (state.regexRunning ? 100U : INFINITE);
                            HANDLE runnerHandle = state.runnerProcess.get();
                            const DWORD handleCount = runnerHandle != nullptr ? 1U : 0U;
                            const DWORD waitResult = MsgWaitForMultipleObjects(handleCount, &runnerHandle, FALSE, waitMs, QS_ALLINPUT);
                            if (handleCount == 1 && waitResult == WAIT_OBJECT_0)
                            {
                                OnRunnerExited(state);
                                continue;
                            }
                            if (waitResult == WAIT_OBJECT_0 + handleCount)
                            {
                                state.RequestFrames(2);
                                continue;
                            }
                            if (state.occluded)
                            {
                                const HRESULT testHr = state.swapChain->Present(0, DXGI_PRESENT_TEST);
                                state.occluded = (testHr == DXGI_STATUS_OCCLUDED);
                                if (!state.occluded)
                                {
                                    state.RequestFrames(4);
                                }
                            }
                            if (state.occluded || (!state.regexRunning && state.activeFrames <= 0))
                            {
                                continue;
                            }
                        }

                        if (state.pendingStyleUpdate)
                        {
                            ApplyImGuiThemeAndScale(state);
                        }

                        if (state.pendingResizeWidth != 0 && state.pendingResizeHeight != 0)
                        {
                            state.renderTargetView.reset();
                            state.swapChain->ResizeBuffers(0, state.pendingResizeWidth, state.pendingResizeHeight, DXGI_FORMAT_UNKNOWN, 0);
                            state.pendingResizeWidth = 0;
                            state.pendingResizeHeight = 0;
                            CreateRenderTarget(state);
                        }

                        ImGui_ImplDX11_NewFrame();
                        ImGui_ImplWin32_NewFrame();
                        ImGui::NewFrame();

                        RenderUi(state);

                        ImGui::Render();

                        const ImVec4& bg = state.palette.windowBg;
                        const float clearColor[4] = { bg.x * bg.w, bg.y * bg.w, bg.z * bg.w, bg.w };
                        ID3D11RenderTargetView* rtv = state.renderTargetView.get();
                        if (rtv != nullptr)
                        {
                            state.d3dContext->OMSetRenderTargets(1, &rtv, nullptr);
                            state.d3dContext->ClearRenderTargetView(rtv, clearColor);
                            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
                        }

                        const HRESULT presentHr = state.swapChain->Present(1, 0);
                        state.occluded = (presentHr == DXGI_STATUS_OCCLUDED);

                        // Process structural actions, dialogs, drag-and-drop, and Rename outside the ImGui frame.
                        ProcessDeferredActions(state);

                        if (state.activeFrames > 0)
                        {
                            --state.activeFrames;
                        }
                    }

                    ShutdownManager(state);
                    state.searchMru.Reset();
                    state.replaceMru.Reset();

                    ImGui_ImplDX11_Shutdown();
                    ImGui_ImplWin32_Shutdown();
                    ImGui::DestroyContext();

                    CleanupDeviceD3D(state);

                    if (IsWindow(hwnd))
                    {
                        DestroyWindow(hwnd);
                    }
                    UnregisterClassW(kWindowClassName, hInstance);
                }
            }
        }
    }

    return exitCode;
}
