#pragma once

#include "Fonts.h"
#include "GridLayout.h"
#include "Hotkey.h"
#include "HotkeyCapture.h"
#include "IconAtlas.h"
#include "Localization.h"
#include "ModuleCatalog.h"
#include "SettingsModel.h"
#include "Updater.h"

#include <SoundPlayer.h>

#include <d3d11.h>
#include <dxgi.h>
#include <wil/com.h>

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace SettingsGui
{
    struct ShortcutRowState
    {
        HotkeyChord chord{};
        int intValue = 0;
        bool boolValue = false;
        std::string displayChordUtf8;
        std::vector<std::string> chips;
        bool systemConflict = false;
        std::vector<size_t> internalConflictRows;
        bool writeError = false;
    };

    struct AppState
    {
        HINSTANCE hInstance = nullptr;
        HWND hwnd = nullptr;

        wil::com_ptr<ID3D11Device> d3dDevice;
        wil::com_ptr<ID3D11DeviceContext> d3dContext;
        wil::com_ptr<IDXGISwapChain> swapChain;
        wil::com_ptr<ID3D11RenderTargetView> renderTargetView;

        AppFonts fonts;
        IconAtlas iconAtlas;
        PowerToys::Sound::SoundPlayer soundPlayer;
        HotkeyCapture hotkeyCapture;

        std::wstring settingsPath;
        std::wstring rootSettingsFolder;
        std::wstring uiStatePath;
        std::wstring exeDirectory;
        std::string productVersionUtf8;

        // Localization (uses %LOCALAPPDATA%\Microsoft\PowerToys\language.json).
        std::string preferredLanguage;
        LocalizationTable i18n;

        UiState uiState{};
        bool uiStateDirty = false;
        int64_t uiStateDirtySinceMs = 0;

        std::array<ModuleSlotInfo, kGridSlotCount> slots{};
        std::array<std::string, kGridSlotCount> displayNamesUtf8{};
        std::array<std::string, kGridSlotCount> descriptionsUtf8{};
        std::array<std::string, kGridSlotCount> shortcutSummariesUtf8{};
        std::array<bool, kGridSlotCount> slotWriteError{};
        std::array<std::string, kGridSlotCount> slotWriteErrorMsg{};

        std::unordered_map<std::wstring, std::string> moduleJsonCache;
        std::vector<ShortcutRowState> shortcutRowStates;
        size_t internalConflictCount = 0;

        // Shortcut ledger filter state.
        std::array<char, 256> ledgerFilterBuf{};
        bool ledgerConflictsOnly = false;
        std::wstring ledgerModuleFilter;
        bool requestFocusFilter = false;
        std::wstring scrollToModuleKey;

        // Status grid interaction state.
        int focusedSlot = 0;
        int pressedSlot = -1;
        int dragSourceSlot = -1;
        bool draggedThisPress = false;
        bool tileDragActive = false;
        int lastHoveredSlot = -1;
        int pendingContextMenuSlot = -1;

        // Modal / toast / animations / sound.
        bool requestOpenAbout = false;
        bool aboutOpen = false;
        bool requestOpenUpdate = false;
        bool updateOpen = false;
        bool updateSwapperTriggered = false;
        Updater::UpdaterController updater;
        std::string toastText;
        bool toastIsError = false;
        int64_t toastExpireMs = 0;
        int64_t lastHoverTickMs = 0;
        bool animationsEnabled = true;
        bool bootSplashActive = false;
        int64_t bootSplashStartMs = 0;
        int64_t captureCursorBlinkStopMs = 0;

        // Render loop state.
        UINT dpi = 96;
        bool minimized = false;
        bool occluded = false;
        bool pendingStyleUpdate = true;
        UINT pendingResizeWidth = 0;
        UINT pendingResizeHeight = 0;
        int activeFrames = 8;

        void RequestFrames(int count = 8) noexcept
        {
            if (count > activeFrames)
            {
                activeFrames = count;
            }
        }

        float GetDpiScale() const noexcept
        {
            return static_cast<float>(dpi) / 96.0f;
        }

        const char* Tr(std::string_view key, const char* fallback = nullptr) const noexcept
        {
            return i18n.Get(key, fallback);
        }
    };
}
