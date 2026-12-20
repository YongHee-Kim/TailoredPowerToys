#pragma once

// Clipboard sharing (runtime spec §2.6, protocol spec §8/§9): local capture, applying received
// data, and the bulk channel (TCPPort) for big text/images and single files.

#include "WorkerSet.h"

#include <MouseWithoutBordersLib.h>

#include <windows.h>

#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace mwbrt
{
    // Data received from a peer, to be placed on the local clipboard by the UI thread.
    struct ClipboardPayload
    {
        enum class Kind
        {
            Text,
            Image,
            File,
        };
        Kind kind = Kind::Text;
        mwb::TextClipboard text;
        mwb::Bytes dib; // packed CF_DIB
        mwb::Bytes png; // original PNG (also published as the "PNG" format)
        std::wstring filePath;
    };

    // Data this machine holds for peers to pull (big clipboard / file / error notice).
    struct BulkData
    {
        enum class Kind
        {
            Text,
            Image,
            File,
            Notice,
        };
        Kind kind = Kind::Text;
        mwb::Bytes bytes;
        std::wstring path;   // File: source path; Notice: notice text
    };

    struct CapturedClipboard
    {
        // Small (≤ 1 MiB) payloads go in-band.
        std::optional<mwb::PackageType> smallType;
        mwb::Bytes smallPayload;
        // Otherwise the data is held for pulls and a Clipboard beat is broadcast.
        std::shared_ptr<const BulkData> bulk;
        size_t fingerprint = 0;
    };

    class IClipboardHost
    {
    public:
        virtual ~IClipboardHost() = default;
        virtual uint32_t ClipLocalId() = 0;
        virtual std::wstring ClipLocalName() = 0;
        virtual std::wstring ClipKey() = 0;
        virtual uint16_t ClipPort() = 0;
        virtual std::wstring ClipName2Ip() = 0;
        virtual bool ClipTransferFileEnabled() = 0;
        virtual std::optional<uint32_t> ClipResolvePoolName(std::wstring_view name) = 0;
        virtual bool ClipHasMessageConnection(uint32_t id) = 0;
        virtual std::shared_ptr<const BulkData> ClipCurrentBulk() = 0;
        virtual void ClipReceived(std::unique_ptr<ClipboardPayload> payload) = 0;
        virtual void ClipNotice(const std::wstring& message) = 0;
        // Pull could not connect: ask the holder to push (ClipboardAsk).
        virtual void ClipPullFailed(uint32_t holderId) = 0;
    };

    class ClipboardSync
    {
    public:
        explicit ClipboardSync(IClipboardHost& host);
        ~ClipboardSync();
        ClipboardSync(const ClipboardSync&) = delete;
        ClipboardSync& operator=(const ClipboardSync&) = delete;

        // Bulk channel. All of these run on worker threads.
        void HandleServerSocket(mwb::SocketHandle socket);
        void Pull(std::wstring holderName, uint32_t holderId);
        void Push(std::wstring requesterName);
        void Stop(unsigned totalMs);

        // UI thread helpers.
        static std::optional<CapturedClipboard> Capture(HWND owner, bool transferFile);
        static bool Apply(HWND owner, const ClipboardPayload& payload);

    private:
        void RunServer(mwb::SocketHandle socket);
        void RunClient(const std::wstring& remoteName, bool clientPush, std::optional<uint32_t> holderIdForRetry);
        bool SendBulk(mwb::AuthenticatedStream& stream);
        bool ReceiveBulk(mwb::AuthenticatedStream& stream, mwb::PostAction postAction);

        IClipboardHost& m_host;
        WorkerSet m_workers;
        std::timed_mutex m_receiveLock;
        std::atomic<bool> m_stopping{ false };
        std::mutex m_streamsLock;
        std::vector<mwb::AuthenticatedStream*> m_activeStreams;
    };
}
