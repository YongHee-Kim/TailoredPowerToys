#pragma once

// Runtime orchestration: settings, pairing key, machine identity, hidden window + tray, timers,
// input capture (controller) and injection (controlled), edge switching, hotkeys, clipboard and
// shutdown. See docs/specs/mouse-without-borders-runtime.md §2.

#include "ClipboardSync.h"
#include "ConnectionManager.h"
#include "InputHooks.h"
#include "RuntimeLogic.h"
#include "Tray.h"
#include "WorkerSet.h"

#include <MouseWithoutBordersLib.h>

#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace mwbrt
{
    class PairingDialog;

    // Immutable view of the configuration used by the hook thread and network callbacks.
    struct Snapshot
    {
        mwb::MwbSettings settings;
        mwb::MachineMatrix matrix;
        std::wstring localName;
        uint32_t localId = 0;
    };

    // Connection state of a matrix slot, shown by colour in the Pair / Setup layout grid.
    enum class SlotState : uint8_t
    {
        Empty,
        Local,
        Connected,
        Offline,
    };

    struct ShortcutSyncStatus
    {
        bool inProgress = false;
        bool isError = false;
        std::wstring message;
    };

    // Data shown by the Pair / Setup dialog.
    struct PairingInfo
    {
        std::wstring localName;
        std::wstring key;
        std::wstring keyStatus; // empty when the key is usable
        mwb::MachineMatrix matrix;
        std::array<SlotState, mwb::MAX_MACHINE> slotState{};
        bool easyMouseEnabled = false;
        ShortcutSyncStatus shortcutSync;
    };

    class App final : public INetEvents, public IClipboardHost
    {
    public:
        static App& Instance();

        // Full lifecycle; returns the process exit code.
        int Run(HINSTANCE instance, DWORD runnerPid);

        // Called from the unhandled-exception filter / terminate handler.
        static void EmergencyRestore() noexcept;

        // ---- Pair / Setup dialog API (any thread) --------------------------------------------
        PairingInfo GetPairingInfo();
        void RequestGenerateKey();
        // Returns an error message, or empty on success.
        std::wstring RequestConnect(const std::wstring& remoteName, const std::wstring& key);
        void RequestApplyMatrix(const mwb::MachineMatrix& matrix);
        // Edge switching (Easy Mouse) on/off; keeps Ctrl/Shift modes when enabling from those.
        void RequestSetEasyMouse(bool enabled);
        void RequestSyncShortcutsFrom(const std::wstring& peerName);
        void RequestFirewallRule();

        // ---- INetEvents ------------------------------------------------------------------------
        void OnPacket(const mwb::Packet& packet, uint32_t peerId) override;
        void OnSmallClipboard(mwb::PackageType type, mwb::Bytes data, uint32_t peerId) override;
        void OnShortcutsData(mwb::Bytes data, uint32_t peerId) override;
        void OnPeerIdentified(uint32_t peerId, const std::wstring& peerName) override;
        void OnPeerDisconnected(uint32_t peerId) override;
        void OnAuthFailure(mwb::AuthError error, const std::wstring& peer) override;
        void OnClipboardSocket(mwb::SocketHandle socket) override;

        // ---- IClipboardHost --------------------------------------------------------------------
        uint32_t ClipLocalId() override;
        std::wstring ClipLocalName() override;
        std::wstring ClipKey() override;
        uint16_t ClipPort() override;
        std::wstring ClipName2Ip() override;
        bool ClipTransferFileEnabled() override;
        std::optional<uint32_t> ClipResolvePoolName(std::wstring_view name) override;
        bool ClipHasMessageConnection(uint32_t id) override;
        std::shared_ptr<const BulkData> ClipCurrentBulk() override;
        void ClipReceived(std::unique_ptr<ClipboardPayload> payload) override;
        void ClipNotice(const std::wstring& message) override;
        void ClipPullFailed(uint32_t holderId) override;

    private:
        App();

        // Startup / shutdown.
        bool LoadInitialState();
        bool CreateMainWindow();
        void Shutdown();
        bool IsSessionAllowed();
        void EvaluateSession();

        // UI-thread helpers.
        static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
        LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);
        void PostInvoke(std::function<void()> fn);
        void Balloon(const std::wstring& text, bool networkOrClipboardStatus);
        void OnTick();
        void OnTrayMenu();
        void UpdateTooltip();
        void OnClipboardUpdate();
        void ReloadSettings();
        void OpenSettingsFile();
        void ToggleEasyMouse(bool fromHotkey);
        void LockAll();

        // Settings.
        void PublishSnapshot();
        std::shared_ptr<const Snapshot> Snap() const { return m_snapshot.load(); }
        void SaveSettings(const std::function<void(mwb::MwbSettings&)>& mutate);
        void ApplyKey(const std::wstring& storedValue, bool generated);

        // Network.
        void ComputeMagicAndRestart();
        void StartNetwork();
        void StopNetwork();
        void RestartNetwork();
        void BroadcastMatrix();
        void SendSimple(mwb::PackageType type, uint32_t des);
        void SendHeartbeat(mwb::PackageType type);
        void LearnPeer(uint32_t id, const std::wstring& name);
        std::optional<uint32_t> ResolveMachineId(std::wstring_view name);

        // Input (hook thread).
        bool OnMouseHook(WPARAM message, const MSLLHOOKSTRUCT& data);
        bool OnKeyboardHook(WPARAM message, const KBDLLHOOKSTRUCT& data);
        bool TryEdgeSwitch(const Point& pt, const Snapshot& snap);
        void SendMouse(uint32_t des, int32_t x, int32_t y, int32_t wheel, int32_t message);
        void SendKey(uint32_t des, uint32_t vk, int32_t flags);
        ModifierState Modifiers() const noexcept;

        // Switching.
        void SwitchTo(uint32_t des, std::optional<Point> universalEntry);
        void ParkLocalCursor(bool hideAtEdge);
        void ReleaseInjectedKeys();
        void MaybePullClipboard();
        void ControlledEdgeCheck(const Point& pos, uint32_t controller);

        HINSTANCE m_instance = nullptr;
        HWND m_hwnd = nullptr;
        DWORD m_runnerPid = 0;
        UINT m_taskbarCreatedMsg = 0;
        Tray m_tray;
        HICON m_icon = nullptr;
        std::unique_ptr<PairingDialog> m_pairing;

        // Settings & identity (guarded by m_lock).
        std::mutex m_lock;
        std::wstring m_settingsPath;
        mwb::MwbSettings m_settings;
        mwb::MachineMatrix m_matrix;
        mwb::MachineMatrix m_incomingMatrix;
        mwb::MachinePool m_pool;
        std::wstring m_localName;
        uint32_t m_localId = 0;
        std::wstring m_key;           // normalized, usable key (empty if unusable)
        std::wstring m_keyStatus;     // reason the key is unusable
        bool m_generatedKey = false;
        uint32_t m_magic = 0;
        uint64_t m_magicGeneration = 0;
        bool m_magicReady = false;
        std::shared_ptr<const BulkData> m_bulk;
        std::vector<std::pair<uint32_t, uint64_t>> m_lastHeard;
        uint32_t m_shortcutSyncPeerId = 0;
        std::wstring m_shortcutSyncPeerName;
        uint64_t m_shortcutSyncRequestedMs = 0;
        ShortcutSyncStatus m_shortcutSyncStatus;
        std::atomic<std::shared_ptr<const Snapshot>> m_snapshot;

        // Session.
        bool m_sessionAllowed = false;
        bool m_sessionLocked = false;
        bool m_loggedUseService = false;

        // Network & subsystems.
        ConnectionManager m_net;
        ClipboardSync m_clipboard;
        InputHooks m_hooks;
        WorkerSet m_background;
        std::atomic<bool> m_sentHello{ false };

        // Control state.
        std::recursive_mutex m_switchLock;
        std::atomic<uint32_t> m_desId{ 0 };
        std::atomic<uint32_t> m_controllerId{ 0 };
        std::atomic<int32_t> m_virtualX{ 32767 };
        std::atomic<int32_t> m_virtualY{ 32767 };
        std::atomic<uint64_t> m_lastSwitchMs{ 0 };
        std::atomic<uint64_t> m_lastNextMachineMs{ 0 };
        std::atomic<uint64_t> m_lastRealInputMs{ 0 };
        std::atomic<uint64_t> m_lastLockPressMs{ 0 };
        KeyStateTracker m_keys;                 // hook thread only
        std::mutex m_injectedLock;
        KeyStateTracker m_injectedKeys;         // keys we injected as down

        // Clipboard state.
        std::atomic<uint64_t> m_lastOwnClipboardWriteMs{ 0 };
        size_t m_lastClipboardFingerprint = 0;
        std::atomic<bool> m_switchedSinceClipboard{ true };
        std::mutex m_beatLock;
        uint32_t m_beatHolder = 0;
        std::wstring m_beatHolderName;
        uint64_t m_beatMs = 0;

        // Timers.
        uint64_t m_lastUpdateSocketsMs = 0;
        uint64_t m_lastBeatMs = 0;
        uint64_t m_lastPlainHeartbeatMs = 0;
        uint64_t m_lastPackageIdSaveMs = 0;
        int32_t m_lastSavedPackageId = 0;
        uint64_t m_lastInputAtBeat = 0;
        std::atomic<uint64_t> m_lastAuthBalloonMs{ 0 };
        size_t m_lastConnectedCount = static_cast<size_t>(-1);
    };
}
