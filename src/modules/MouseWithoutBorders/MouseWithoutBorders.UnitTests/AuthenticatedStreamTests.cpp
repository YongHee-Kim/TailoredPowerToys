#include "TestUtil.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace mwbtest;
using namespace mwb;

namespace
{
    constexpr std::string_view MsgClientHello = "4d5742010001000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
    constexpr std::string_view MsgServerHello = "4d5742010000404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f";
    constexpr std::string_view MsgKc2s = "6ade8dd28e42d5b4f4e910427ef8e10c5c9cd744c900dc8822f20c1507b678ec";
    constexpr std::string_view MsgKs2c = "9ce36c9873e39fb8092e0824473b204355d4e6cd3e8d8d7e6cabcc08a4cfac27";
    constexpr std::string_view ClientRec0 = "0000858490387f0f8857782cfd46cb4e693b";
    constexpr std::string_view ServerRec0 = "000005fa4be94148a9017bb4dcda87907559";
    constexpr std::string_view ClientRec1Hello = "00055e9051f60b6f7d5003145d587885d3634d408edaa4";
    constexpr std::string_view ServerRec1Bytes =
        "0040249e4ab9ca005b5e740076fcdb44b0b3add20b2cc34a2c33fa9631edca9ec78057f6e03721e88ac14bbdb82bb9fb587028e9e4de8e80a18c997ef4ecfe0986b9196e13f5675b0c6c84189b8afeada6c8";

    constexpr std::string_view ClipClientHello = "4d5742010101000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
    constexpr std::string_view ClipServerHello = "4d5742010100404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f";
    constexpr std::string_view ClipKc2s = "02865a5d7e06d0bd757bb1148cf387e93bdb842de095b29342eede169183507e";
    constexpr std::string_view ClipKs2c = "3edc08df16c72a73b08124b1ba23a53e9505d8ecc2374f43068119951e271572";

    struct OpenedPair
    {
        std::unique_ptr<AuthenticatedStream> client;
        std::unique_ptr<AuthenticatedStream> server;
        AuthError clientError = AuthError::None;
        AuthError serverError = AuthError::None;
    };

    OpenedPair OpenPair(std::unique_ptr<IByteStream> a, std::unique_ptr<IByteStream> b, Channel channel, std::wstring_view clientKey = TestKey, std::wstring_view serverKey = TestKey)
    {
        OpenedPair p;
        p.client = std::make_unique<AuthenticatedStream>(std::move(a));
        p.server = std::make_unique<AuthenticatedStream>(std::move(b));
        AuthOptions co;
        co.challenge = Seq32(0x00);
        AuthOptions so;
        so.challenge = Seq32(0x40);
        std::thread t([&] { p.serverError = p.server->Open(serverKey, false, channel, so); });
        p.clientError = p.client->Open(clientKey, true, channel, co);
        t.join();
        return p;
    }

    // Manually performs the client side of the handshake against a real server on `raw`.
    struct RawClient
    {
        std::unique_ptr<IByteStream> raw;
        AesGcm send;
        AesGcm recv;
        uint32_t sendSeq = 1;
    };

    void RawClientHandshake(RawClient& rc)
    {
        const Hello hello = BuildHello(Channel::Message, true, Seq32(0));
        Assert::IsTrue(rc.raw->Write(hello));
        Hello server{};
        Assert::IsTrue(ReadExact(*rc.raw, server) == ReadStatus::Ok);
        Bytes transcript(hello.begin(), hello.end());
        transcript.insert(transcript.end(), server.begin(), server.end());
        auto keys = DeriveSessionKeys(TestKey, transcript);
        Assert::IsTrue(keys.has_value());
        Assert::IsTrue(rc.send.SetKey(keys->clientToServer));
        Assert::IsTrue(rc.recv.SetKey(keys->serverToClient));
        Assert::IsTrue(rc.raw->Write(EncryptRecord(rc.send, 0, {})));
        uint8_t rec0[18]{};
        Assert::IsTrue(ReadExact(*rc.raw, rec0) == ReadStatus::Ok);
    }

    // Opens a real server against a raw client.
    std::unique_ptr<AuthenticatedStream> OpenServerWithRawClient(RawClient& rc)
    {
        auto [a, b] = CreateMemoryPipe();
        rc.raw = std::move(a);
        auto server = std::make_unique<AuthenticatedStream>(std::move(b));
        AuthError err = AuthError::Transport;
        AuthOptions so;
        so.challenge = Seq32(0x40);
        std::thread t([&] { err = server->Open(TestKey, false, Channel::Message, so); });
        RawClientHandshake(rc);
        t.join();
        Assert::IsTrue(err == AuthError::None);
        return server;
    }

    AuthError OpenServerAgainstHello(const Hello& peerHello)
    {
        auto [a, b] = CreateMemoryPipe();
        Assert::IsTrue(a->Write(peerHello));
        AuthenticatedStream server(std::move(b));
        AuthOptions so;
        so.challenge = Seq32(0x40);
        return server.Open(TestKey, false, Channel::Message, so);
    }
}

TEST_CLASS(AuthenticatedStreamTests)
{
public:
    TEST_METHOD(HelloBytes)
    {
        AssertHex(MsgClientHello, BuildHello(Channel::Message, true, Seq32(0x00)));
        AssertHex(MsgServerHello, BuildHello(Channel::Message, false, Seq32(0x40)));
        AssertHex(ClipClientHello, BuildHello(Channel::Clipboard, true, Seq32(0x00)));
        AssertHex(ClipServerHello, BuildHello(Channel::Clipboard, false, Seq32(0x40)));
    }

    TEST_METHOD(KeyDerivationMessageChannel)
    {
        Bytes transcript = Hex(MsgClientHello);
        const Bytes s = Hex(MsgServerHello);
        transcript.insert(transcript.end(), s.begin(), s.end());
        auto keys = DeriveSessionKeys(TestKey, transcript);
        Assert::IsTrue(keys.has_value());
        AssertHex(MsgKc2s, keys->clientToServer);
        AssertHex(MsgKs2c, keys->serverToClient);
    }

    TEST_METHOD(KeyDerivationClipboardChannel)
    {
        Bytes transcript = Hex(ClipClientHello);
        const Bytes s = Hex(ClipServerHello);
        transcript.insert(transcript.end(), s.begin(), s.end());
        auto keys = DeriveSessionKeys(TestKey, transcript);
        Assert::IsTrue(keys.has_value());
        AssertHex(ClipKc2s, keys->clientToServer);
        AssertHex(ClipKs2c, keys->serverToClient);
    }

    TEST_METHOD(RecordKnownAnswers)
    {
        auto [a, b] = CreateMemoryPipe();
        auto lock = std::make_shared<std::mutex>();
        auto clientOut = std::make_shared<Bytes>();
        auto serverOut = std::make_shared<Bytes>();
        auto pair = OpenPair(std::make_unique<TapStream>(std::move(a), clientOut, lock),
                             std::make_unique<TapStream>(std::move(b), serverOut, lock),
                             Channel::Message);
        Assert::IsTrue(pair.clientError == AuthError::None);
        Assert::IsTrue(pair.serverError == AuthError::None);

        const std::string hello = "hello";
        Assert::IsTrue(pair.client->Write(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(hello.data()), hello.size())));
        Bytes b64(64);
        for (size_t i = 0; i < 64; ++i)
            b64[i] = static_cast<uint8_t>(i);
        Assert::IsTrue(pair.server->Write(b64));

        uint8_t got5[5]{};
        Assert::IsTrue(ReadExact(*pair.server, got5) == ReadStatus::Ok);
        Assert::IsTrue(std::equal(std::begin(got5), std::end(got5), hello.begin()));
        Bytes got64(64);
        Assert::IsTrue(ReadExact(*pair.client, got64) == ReadStatus::Ok);
        Assert::IsTrue(got64 == b64);

        std::lock_guard g(*lock);
        const std::string expClient = std::string(MsgClientHello) + std::string(ClientRec0) + std::string(ClientRec1Hello);
        const std::string expServer = std::string(MsgServerHello) + std::string(ServerRec0) + std::string(ServerRec1Bytes);
        AssertHex(expClient, *clientOut, L"client wire bytes");
        AssertHex(expServer, *serverOut, L"server wire bytes");
    }

    TEST_METHOD(RoundTripLargeAndCompleteWriting)
    {
        auto [a, b] = CreateMemoryPipe();
        auto lock = std::make_shared<std::mutex>();
        auto clientOut = std::make_shared<Bytes>();
        auto pair = OpenPair(std::make_unique<TapStream>(std::move(a), clientOut, lock), std::move(b), Channel::Clipboard);
        Assert::IsTrue(pair.clientError == AuthError::None && pair.serverError == AuthError::None);

        Bytes payload(40000);
        Assert::IsTrue(RandomBytes(payload));
        size_t before = 0;
        {
            std::lock_guard g(*lock);
            before = clientOut->size();
        }

        Bytes received;
        ptrdiff_t lastRead = -2;
        std::thread reader([&] {
            uint8_t buf[5000];
            for (;;)
            {
                const ptrdiff_t n = pair.server->Read(buf);
                if (n <= 0)
                {
                    lastRead = n;
                    break;
                }
                received.insert(received.end(), buf, buf + n);
            }
        });
        Assert::IsTrue(pair.client->Write(payload));
        Assert::IsTrue(pair.client->CompleteWriting());
        reader.join();
        Assert::AreEqual<ptrdiff_t>(0, lastRead);
        Assert::IsTrue(received == payload);
        // 3 data records (16384+16384+7232) + 1 empty end record.
        {
            std::lock_guard g(*lock);
            Assert::AreEqual<size_t>(40000 + 4 * 18, clientOut->size() - before);
        }
        Assert::IsFalse(pair.client->Write(payload), L"write after CompleteWriting must fail");
        uint8_t one[1];
        Assert::AreEqual<ptrdiff_t>(0, pair.server->Read(one), L"EOF is sticky");

        // Reverse direction still works.
        const uint8_t msg[3] = { 1, 2, 3 };
        Assert::IsTrue(pair.server->Write(msg));
        uint8_t back[3]{};
        Assert::IsTrue(ReadExact(*pair.client, back) == ReadStatus::Ok);
        Assert::AreEqual<uint8_t>(3, back[2]);
    }

    TEST_METHOD(EmptyKeyFailsBeforeSending)
    {
        auto [a, b] = CreateMemoryPipe();
        AuthenticatedStream s(std::move(a));
        Assert::IsTrue(s.Open(L"   ", true, Channel::Message) == AuthError::PairingSetupRequired);
        // Nothing was written: closing the stream gives the peer a clean EOF.
        s.Close();
        uint8_t buf[1];
        Assert::AreEqual<ptrdiff_t>(0, b->Read(buf));
        Assert::AreEqual(std::wstring(L"Pairing setup is required."), std::wstring(AuthErrorMessage(AuthError::PairingSetupRequired)));
    }

    TEST_METHOD(WrongProtocolBytes)
    {
        Hello h = BuildHello(Channel::Message, true, Seq32(0));
        h[3] = 0x02;
        Assert::IsTrue(OpenServerAgainstHello(h) == AuthError::UnsupportedProtocolVersion);
        Hello legacy{};
        Assert::IsTrue(OpenServerAgainstHello(legacy) == AuthError::UnsupportedProtocolVersion);
        Assert::AreEqual(std::wstring(L"Update Mouse Without Borders on both computers to the same version. Keep your existing pairing key."),
                         std::wstring(AuthErrorMessage(AuthError::UnsupportedProtocolVersion)));
    }

    TEST_METHOD(ChannelMismatch)
    {
        Assert::IsTrue(OpenServerAgainstHello(BuildHello(Channel::Clipboard, true, Seq32(0))) == AuthError::ChannelOrRoleMismatch);
        Assert::AreEqual(std::wstring(L"The connection channel or role does not match."), std::wstring(AuthErrorMessage(AuthError::ChannelOrRoleMismatch)));
    }

    TEST_METHOD(SameRoleMismatch)
    {
        Assert::IsTrue(OpenServerAgainstHello(BuildHello(Channel::Message, false, Seq32(0))) == AuthError::ChannelOrRoleMismatch);

        auto [a, b] = CreateMemoryPipe();
        AuthenticatedStream c1(std::move(a));
        AuthenticatedStream c2(std::move(b));
        AuthError e2 = AuthError::None;
        std::thread t([&] { e2 = c2.Open(TestKey, true, Channel::Message); });
        const AuthError e1 = c1.Open(TestKey, true, Channel::Message);
        t.join();
        Assert::IsTrue(e1 == AuthError::ChannelOrRoleMismatch);
        Assert::IsTrue(e2 == AuthError::ChannelOrRoleMismatch);
    }

    TEST_METHOD(WrongKeyFailsKeyConfirmation)
    {
        auto [a, b] = CreateMemoryPipe();
        auto pair = OpenPair(std::move(a), std::move(b), Channel::Message, TestKey, L"SomeOtherPairingKey12345");
        Assert::IsTrue(pair.clientError == AuthError::KeyConfirmationFailed);
        Assert::IsTrue(pair.serverError == AuthError::KeyConfirmationFailed);
        Assert::IsTrue(pair.client->IsAborted());
        Assert::IsFalse(pair.client->Write(Bytes(1)));
    }

    TEST_METHOD(TamperedCiphertextAborts)
    {
        RawClient rc;
        auto server = OpenServerWithRawClient(rc);
        const uint8_t plain[5] = { 'h', 'e', 'l', 'l', 'o' };
        Bytes rec = EncryptRecord(rc.send, 1, plain);
        rec[3] ^= 0x01;
        Assert::IsTrue(rc.raw->Write(rec));
        uint8_t buf[16];
        Assert::IsTrue(server->Read(buf) < 0);
        Assert::IsTrue(server->IsAborted());
        Assert::IsTrue(server->Read(buf) < 0, L"further reads fail");
        Assert::IsFalse(server->Write(plain), L"further writes fail");
    }

    TEST_METHOD(TamperedTagAborts)
    {
        RawClient rc;
        auto server = OpenServerWithRawClient(rc);
        const uint8_t plain[5] = { 1, 2, 3, 4, 5 };
        Bytes rec = EncryptRecord(rc.send, 1, plain);
        rec.back() ^= 0x80;
        Assert::IsTrue(rc.raw->Write(rec));
        uint8_t buf[16];
        Assert::IsTrue(server->Read(buf) < 0);
        Assert::IsTrue(server->IsAborted());
    }

    TEST_METHOD(TamperedHeaderAborts)
    {
        RawClient rc;
        auto server = OpenServerWithRawClient(rc);
        const uint8_t plain[5] = { 1, 2, 3, 4, 5 };
        Bytes rec = EncryptRecord(rc.send, 1, plain);
        rec[1] = 4; // length 5 -> 4: AAD and body change
        Assert::IsTrue(rc.raw->Write(rec));
        uint8_t buf[16];
        Assert::IsTrue(server->Read(buf) < 0);
        Assert::IsTrue(server->IsAborted());
    }

    TEST_METHOD(OversizeRecordRejected)
    {
        RawClient rc;
        auto server = OpenServerWithRawClient(rc);
        const uint8_t header[2] = { 0x40, 0x01 }; // 16385
        Assert::IsTrue(rc.raw->Write(header));
        uint8_t buf[16];
        Assert::IsTrue(server->Read(buf) < 0);
        Assert::IsTrue(server->IsAborted());
    }

    TEST_METHOD(ValidRawRecordAccepted)
    {
        RawClient rc;
        auto server = OpenServerWithRawClient(rc);
        const uint8_t plain[5] = { 'h', 'e', 'l', 'l', 'o' };
        Bytes rec = EncryptRecord(rc.send, 1, plain);
        AssertHex(ClientRec1Hello, rec);
        Assert::IsTrue(rc.raw->Write(rec));
        uint8_t buf[5]{};
        Assert::IsTrue(ReadExact(*server, buf) == ReadStatus::Ok);
        Assert::AreEqual<uint8_t>('o', buf[4]);
    }

    TEST_METHOD(PeerClosesMidRecord)
    {
        RawClient rc;
        auto server = OpenServerWithRawClient(rc);
        const uint8_t plain[5] = { 1, 2, 3, 4, 5 };
        Bytes rec = EncryptRecord(rc.send, 1, plain);
        Assert::IsTrue(rc.raw->Write(std::span<const uint8_t>(rec).first(6)));
        rc.raw->Close();
        uint8_t buf[16];
        Assert::IsTrue(server->Read(buf) < 0);
        Assert::IsTrue(server->IsAborted());
    }

    TEST_METHOD(HandshakeTimeout)
    {
        auto [a, b] = CreateMemoryPipe();
        AuthenticatedStream s(std::move(a));
        AuthOptions o;
        o.timeoutMs = 200;
        Assert::IsTrue(s.Open(TestKey, true, Channel::Message, o) == AuthError::Timeout);
    }
};
