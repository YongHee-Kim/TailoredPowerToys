#include "TestUtil.h"
#include "RuntimeLogic.h"

#include <set>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace mwbtest;
using namespace mwb;

namespace
{
    constexpr uint32_t Magic = 0x2F30262C;

    constexpr std::string_view FrameHandshake = "7e0a302f0100000044332211000000000000000000000000000000000000000050432d414c504841202020202020202020202020202020202020202020202020";
    constexpr std::string_view FrameMouse7 = "7b8a302f070000004433221188776655ff7f0000004000000000000000020000";
    constexpr std::string_view FrameKey8 = "7a8c302f08000000443322118877665500000000000000004100000080000000";
    constexpr std::string_view FrameMouse9 = "7b58302f090000004433221188776655fbffffff0300000088ffffff0a020000";
    constexpr std::string_view FrameMatrix10 = "8269302f0a00000001000000ff0000000000000000000000000000000000000050432d4245544120202020202020202020202020202020202020202020202020";

    Packet ParseWire(std::string_view hex)
    {
        auto [a, b] = CreateMemoryPipe();
        Assert::IsTrue(a->Write(Hex(hex)));
        Packet p;
        Assert::IsTrue(ReadMessageFrame(*b, Magic, p) == FrameStatus::Ok);
        Assert::AreEqual<uint8_t>(0, p.raw[1]);
        Assert::AreEqual<uint8_t>(0, p.raw[2]);
        Assert::AreEqual<uint8_t>(0, p.raw[3]);
        Assert::AreEqual<int32_t>(Hex(hex)[0], p.TypeValue());
        return p;
    }

    class FixedRandom final : public IRandom
    {
    public:
        explicit FixedRandom(uint8_t v) : m_v(v) {}
        bool Fill(std::span<uint8_t> out) noexcept override
        {
            for (auto& b : out)
                b = m_v++;
            return true;
        }

    private:
        uint8_t m_v;
    };
}

TEST_CLASS(PairingKeyTests)
{
public:
    TEST_METHOD(ValidationTable)
    {
        Assert::IsFalse(IsValidKey(L"mwb-dpapi:v1:AQID"));
        Assert::IsFalse(IsValidKey(L" MWB-DPAPI:v2:AQID "));
        Assert::IsFalse(IsValidKey(L"mwb- dpapi:v1:AQID"));
        Assert::AreEqual(std::wstring(L"mwb-dpapi:v1:AQID"), NormalizeKey(L"mwb- dpapi:v1:AQID"));
        Assert::IsFalse(IsValidKey(std::wstring(16, L' ')));
        Assert::IsFalse(IsValidKey(L"123456789012345"));
        Assert::IsTrue(IsValidKey(L"1234 5678\t9012\r\n3456"));
        Assert::IsTrue(IsValidKey(L"MwbEncryptionTestKey1234"));
        Assert::AreEqual(std::wstring(L"Key must have at least 16 characters in length (spaces are discarded). Key must be auto generated in one of the machines."),
                         std::wstring(KeyValidationError));
    }

    TEST_METHOD(GeneratorShape)
    {
        const std::wstring_view sets[] = { L"abcdefghjkmnpqrstuvxyz", L"ABCDEFGHJKMNPQRSTUVXYZ", L"123456789", L"~!@#$%^*()_-+=:;<,>.?/\\|[]" };
        for (int round = 0; round < 50; ++round)
        {
            const std::wstring k = GenerateKey();
            Assert::AreEqual<size_t>(16, k.size());
            for (size_t i = 0; i < k.size(); ++i)
                Assert::IsTrue(sets[i % 4].find(k[i]) != std::wstring_view::npos, L"char class cycle");
            Assert::IsTrue(IsValidKey(k));
        }
        FixedRandom r(0);
        const std::wstring k = GenerateKey(r);
        // bytes 0,1,2,3,4,... -> set[i%4][byte % size]
        Assert::AreEqual(L'a', k[0]);
        Assert::AreEqual(L'B', k[1]);
        Assert::AreEqual(L'3', k[2]);
        Assert::AreEqual(L'#', k[3]);
    }

    TEST_METHOD(MagicNumberVectors)
    {
        Assert::AreEqual<uint32_t>(0x2F30262Cu, Get24BitHash(L"MwbEncryptionTestKey1234"));
        Assert::AreEqual<uint32_t>(0x11C9FA00u, Get24BitHash(L"ABCDEFGHJKMNPQRS"));
        Assert::AreEqual<uint32_t>(0u, Get24BitHash(L""));
    }

    TEST_METHOD(ResolveStoredKeyCases)
    {
        auto gen = ResolveStoredKey(L"");
        Assert::IsTrue(gen.status == StoredKeyStatus::Generated);
        Assert::AreEqual<size_t>(16, gen.key.size());
        Assert::IsTrue(ResolveStoredKey(L"mwb-dpapi:v1:AQID").status == StoredKeyStatus::ModeMismatch);
        Assert::IsTrue(ResolveStoredKey(L"short").status == StoredKeyStatus::Invalid);
        auto ok = ResolveStoredKey(L"MwbEncryption TestKey1234");
        Assert::IsTrue(ok.status == StoredKeyStatus::Ok);
        Assert::AreEqual(std::wstring(L"MwbEncryptionTestKey1234"), ok.key);
        PassthroughCodec pt;
        Assert::AreEqual(std::wstring(L"abc"), *pt.Unprotect(*pt.Protect(L"abc")));
    }

    TEST_METHOD(DpapiNgRoundTrip)
    {
        DpapiNgCodec codec;
        Assert::IsFalse(codec.Sid().empty());
        auto stored = codec.Protect(L"MwbEncryptionTestKey1234");
        Assert::IsTrue(stored.has_value());
        Assert::IsTrue(stored->starts_with(L"mwb-dpapi:v1:"));
        Assert::IsTrue(HasDpapiPrefix(*stored));
        auto back = codec.Unprotect(*stored);
        Assert::IsTrue(back.has_value());
        Assert::AreEqual(std::wstring(L"MwbEncryptionTestKey1234"), *back);

        // Malformed Base64 / empty.
        Assert::IsFalse(codec.Unprotect(L"mwb-dpapi:v1:").has_value());
        Assert::IsFalse(codec.Unprotect(L"mwb-dpapi:v1:@@@@").has_value());
        Assert::IsFalse(codec.Unprotect(L"mwb-dpapi:v1:AQI").has_value());
        // Wrong prefix (decrypt requires exact ordinal "mwb-dpapi:v1:").
        std::wstring upper = *stored;
        upper.replace(0, 13, L"MWB-DPAPI:v1:");
        Assert::IsFalse(codec.Unprotect(upper).has_value());
        std::wstring v2 = *stored;
        v2[11] = L'2';
        Assert::IsFalse(codec.Unprotect(v2).has_value());
        // Tampered blob.
        auto blob = Base64Decode(std::wstring_view(*stored).substr(13));
        Assert::IsTrue(blob.has_value());
        (*blob)[blob->size() - 5] ^= 0x01;
        Assert::IsFalse(codec.Unprotect(L"mwb-dpapi:v1:" + Base64Encode(*blob)).has_value());
        // Different SID.
        Bytes otherSid = codec.Sid();
        otherSid.back() ^= 0x01;
        DpapiNgCodec other(otherSid);
        Assert::IsFalse(other.Unprotect(*stored).has_value());
    }
};

TEST_CLASS(PacketFrameTests)
{
public:
    TEST_METHOD(LayoutOffsets)
    {
        Packet p;
        p.SetType(PackageType::Mouse);
        p.SetId(0x01020304);
        p.SetSrc(0x11223344);
        p.SetDes(0x55667788);
        p.SetMouse(1, 2, 3, 4);
        Assert::AreEqual<uint8_t>(123, p.raw[0]);
        Assert::AreEqual<uint8_t>(0x04, p.raw[4]);
        Assert::AreEqual<uint8_t>(0x44, p.raw[8]);
        Assert::AreEqual<uint8_t>(0x88, p.raw[12]);
        Assert::AreEqual<uint8_t>(1, p.raw[16]);
        Assert::AreEqual<uint8_t>(2, p.raw[20]);
        Assert::AreEqual<uint8_t>(3, p.raw[24]);
        Assert::AreEqual<uint8_t>(4, p.raw[28]);
        Assert::AreEqual<int32_t>(3, p.KeyVk());
        Assert::AreEqual<int32_t>(4, p.KeyFlags());
        Assert::AreEqual<uint32_t>(1, p.Machine(0));
        Assert::AreEqual<uint32_t>(4, p.Machine(3));
        Assert::AreEqual<uint32_t>(1, p.PostActionValue());
        Assert::AreEqual<int64_t>(0x0000000200000001LL, p.DateTime());
        Assert::AreEqual<size_t>(32, p.WireSize());

        p.SetMachineName(L"Ünïcode-PC-name-that-is-way-longer-than-32");
        Assert::AreEqual<uint8_t>('?', p.raw[32]);
        Assert::AreEqual(std::wstring(L"?n?code-PC-name-that-is-way-long"), p.MachineName());
        p.SetMachineName(L"AB");
        Assert::AreEqual<uint8_t>(0x20, p.raw[63]);
        Assert::AreEqual(std::wstring(L"AB"), p.MachineName());
        p.raw[34] = 0;
        Assert::AreEqual(std::wstring(L"AB"), p.MachineName());
    }

    TEST_METHOD(FrameVectorsSerialize)
    {
        Packet h = MakeHandshakePacket(0x11223344, L"PC-ALPHA");
        h.SetId(1);
        AssertHex(FrameHandshake, EncodeFrame(h, Magic));

        Packet m(PackageType::Mouse);
        m.SetId(7);
        m.SetSrc(0x11223344);
        m.SetDes(0x55667788);
        m.SetMouse(32767, 16384, 0, 0x200);
        AssertHex(FrameMouse7, EncodeFrame(m, Magic));

        Packet k(PackageType::Keyboard);
        k.SetId(8);
        k.SetSrc(0x11223344);
        k.SetDes(0x55667788);
        k.SetKeyboard(0x41, 0x80);
        AssertHex(FrameKey8, EncodeFrame(k, Magic));

        Packet m9(PackageType::Mouse);
        m9.SetId(9);
        m9.SetSrc(0x11223344);
        m9.SetDes(0x55667788);
        m9.SetMouse(-5, 3, -120, 0x20A);
        AssertHex(FrameMouse9, EncodeFrame(m9, Magic));

        MachineMatrix mx;
        mx.slots = { L"PC-BETA", L"", L"", L"" };
        mx.oneRow = true;
        mx.circle = true;
        Packet x = EncodeMatrixPackets(mx)[0];
        x.SetId(10);
        AssertHex(FrameMatrix10, EncodeFrame(x, Magic));
    }

    TEST_METHOD(FrameVectorsParse)
    {
        Packet h = ParseWire(FrameHandshake);
        Assert::IsTrue(h.Type() == PackageType::Handshake);
        Assert::AreEqual<int32_t>(1, h.Id());
        Assert::AreEqual<uint32_t>(0x11223344, h.Src());
        Assert::AreEqual<uint32_t>(0, h.Des());
        Assert::AreEqual(std::wstring(L"PC-ALPHA"), h.MachineName());
        Assert::IsTrue(ValidateIdentification(h));

        Packet m = ParseWire(FrameMouse7);
        Assert::IsTrue(m.Type() == PackageType::Mouse);
        Assert::AreEqual<int32_t>(7, m.Id());
        Assert::AreEqual<uint32_t>(0x55667788, m.Des());
        Assert::AreEqual<int32_t>(32767, m.MouseX());
        Assert::AreEqual<int32_t>(16384, m.MouseY());
        Assert::AreEqual<int32_t>(0, m.WheelDelta());
        Assert::AreEqual<int32_t>(0x200, m.MouseFlags());

        Packet k = ParseWire(FrameKey8);
        Assert::IsTrue(k.Type() == PackageType::Keyboard);
        Assert::AreEqual<int32_t>(8, k.Id());
        Assert::AreEqual<int32_t>(0x41, k.KeyVk());
        Assert::AreEqual<int32_t>(0x80, k.KeyFlags());
        const auto inj = DecodeKeyboard(k);
        Assert::IsTrue(inj.keyUp);
        Assert::IsFalse(inj.extended);

        Packet m9 = ParseWire(FrameMouse9);
        Assert::AreEqual<int32_t>(-5, m9.MouseX());
        Assert::AreEqual<int32_t>(3, m9.MouseY());
        Assert::AreEqual<int32_t>(-120, m9.WheelDelta());
        Assert::AreEqual<int32_t>(0x20A, m9.MouseFlags());

        Packet x = ParseWire(FrameMatrix10);
        Assert::AreEqual<int32_t>(0x82, x.TypeValue());
        Assert::AreEqual<int32_t>(10, x.Id());
        Assert::AreEqual<uint32_t>(1, x.Src());
        Assert::AreEqual<uint32_t>(255, x.Des());
        Assert::AreEqual(std::wstring(L"PC-BETA"), x.MachineName());
    }

    TEST_METHOD(CorruptChecksumOrMagicIsInvalid)
    {
        Bytes bad = Hex(FrameMouse7);
        bad[1] ^= 0x01;
        std::array<uint8_t, 32> head{};
        std::copy_n(bad.begin(), 32, head.begin());
        NormalizeFrameHead(head, Magic);
        Assert::AreEqual<uint8_t>(0xFF, head[0]);

        bad = Hex(FrameMouse7);
        bad[20] ^= 0x01; // covered byte changed
        std::copy_n(bad.begin(), 32, head.begin());
        NormalizeFrameHead(head, Magic);
        Assert::AreEqual<uint8_t>(0xFF, head[0]);

        Bytes good = Hex(FrameMouse7);
        std::copy_n(good.begin(), 32, head.begin());
        NormalizeFrameHead(head, 0x2F31262C); // wrong magic
        Assert::AreEqual<uint8_t>(0xFF, head[0]);

        // Over a stream: Invalid -> protocol error.
        auto [a, b] = CreateMemoryPipe();
        Assert::IsTrue(a->Write(good));
        Packet p;
        Assert::IsTrue(ReadMessageFrame(*b, 0x12340000, p) == FrameStatus::ProtocolError);
        Assert::IsTrue(p.Type() == PackageType::Invalid);

        // Big-packet trailing bytes are not covered by the checksum.
        Bytes hs = Hex(FrameHandshake);
        hs[40] = 'Z';
        auto [c, d] = CreateMemoryPipe();
        Assert::IsTrue(c->Write(hs));
        Assert::IsTrue(ReadMessageFrame(*d, Magic, p) == FrameStatus::Ok);

        // Short read -> ended.
        auto [e, f] = CreateMemoryPipe();
        Assert::IsTrue(e->Write(std::span<const uint8_t>(good).first(10)));
        e->Close();
        Assert::IsTrue(ReadMessageFrame(*f, Magic, p) == FrameStatus::Ended);
    }

    TEST_METHOD(BigSmallClassification)
    {
        const std::set<PackageType> big = {
            PackageType::Hello, PackageType::Awake, PackageType::Heartbeat, PackageType::Heartbeat_ex, PackageType::Handshake,
            PackageType::HandshakeAck, PackageType::ClipboardPush, PackageType::Clipboard, PackageType::ClipboardAsk,
            PackageType::ClipboardImage, PackageType::ClipboardText, PackageType::ClipboardDataEnd, PackageType::ShortcutsData,
            PackageType::Matrix, PackageType::Error, PackageType::Invalid,
        };
        for (PackageType t : AllPackageTypes())
        {
            const bool expected = big.contains(t);
            Assert::AreEqual(expected, IsBigPackage(t), std::to_wstring(static_cast<int>(t)).c_str());
        }
        for (int32_t t = 0x80; t <= 0x87; ++t)
            Assert::IsTrue(IsBigPackage(t));
        Assert::IsFalse(IsBigPackage(PackageType::Heartbeat_ex_l2));
        Assert::IsFalse(IsBigPackage(PackageType::Mouse));
        Assert::IsFalse(IsBigPackage(0));
    }

    TEST_METHOD(PrepareOutgoingAssignsIdAndSrc)
    {
        PackageIdCounter ids(41);
        Packet p(PackageType::Heartbeat);
        PrepareOutgoing(p, ids, 777);
        Assert::AreEqual<int32_t>(42, p.Id());
        Assert::AreEqual<uint32_t>(777, p.Src());
        Packet q(PackageType::Heartbeat);
        q.SetSrc(5);
        PrepareOutgoing(q, ids, 777);
        Assert::AreEqual<int32_t>(43, q.Id());
        Assert::AreEqual<uint32_t>(5, q.Src());
    }

    TEST_METHOD(Identification)
    {
        Assert::IsTrue(ValidateIdentification(MakeHandshakePacket(1234, L"PC")));
        Assert::IsFalse(ValidateIdentification(MakeHandshakePacket(0, L"PC")));
        Assert::IsFalse(ValidateIdentification(MakeHandshakePacket(255, L"PC")));
        Assert::IsFalse(ValidateIdentification(MakeHandshakePacket(1234, L"   ")));
        Assert::IsFalse(ValidateIdentification(MakeHandshakePacket(1234, L"")));
        Packet hb(PackageType::Heartbeat);
        hb.SetSrc(1234);
        hb.SetMachineName(L"PC");
        Assert::IsFalse(ValidateIdentification(hb));
        Assert::IsFalse(IsValidMachineId(0));
        Assert::IsFalse(IsValidMachineId(255));
        Assert::IsTrue(IsValidMachineId(256));

        // Post-identification.
        Assert::IsTrue(IsProtocolErrorAfterIdentification(static_cast<int32_t>(PackageType::Handshake)));
        Assert::IsTrue(IsProtocolErrorAfterIdentification(static_cast<int32_t>(PackageType::HandshakeAck)));
        Assert::IsTrue(IsProtocolErrorAfterIdentification(static_cast<int32_t>(PackageType::Error)));
        Assert::IsTrue(IsProtocolErrorAfterIdentification(static_cast<int32_t>(PackageType::Invalid)));
        Assert::IsFalse(IsProtocolErrorAfterIdentification(static_cast<int32_t>(PackageType::Mouse)));
        Assert::IsTrue(ClassifyPacket(static_cast<int32_t>(PackageType::Handshake)) == DispatchKind::ProtocolError);
        Assert::IsTrue(ClassifyPacket(0x84) == DispatchKind::Matrix);
        Assert::IsTrue(ClassifyPacket(static_cast<int32_t>(PackageType::ExplorerDragDrop)) == DispatchKind::Deferred);
        Assert::IsTrue(ClassifyPacket(static_cast<int32_t>(PackageType::ShortcutsAsk)) == DispatchKind::ShortcutsAsk);
        Assert::IsTrue(ClassifyPacket(static_cast<int32_t>(PackageType::ShortcutsData)) == DispatchKind::ShortcutsData);
        Assert::IsTrue(ClassifyPacket(static_cast<int32_t>(PackageType::ShortcutsDataEnd)) == DispatchKind::ShortcutsData);
        Assert::IsTrue(ClassifyPacket(static_cast<int32_t>(PackageType::Hi)) == DispatchKind::Ignore);

        Assert::IsTrue(MakePostIdentificationHeartbeat(true, L"A").Type() == PackageType::Heartbeat_ex);
        Assert::IsTrue(MakePostIdentificationHeartbeat(false, L"A").Type() == PackageType::Heartbeat);
        Assert::AreEqual<uint32_t>(ID_ALL, MakePostIdentificationHeartbeat(false, L"A").Des());

        Assert::IsTrue(ShouldRouteTo(5, 5, false));
        Assert::IsFalse(ShouldRouteTo(5, 6, true));
        Assert::IsTrue(ShouldRouteTo(ID_ALL, 6, true));
    }

    TEST_METHOD(ShortcutsPayloadChunkAndAssemble)
    {
        const std::string sample = R"({"v":1,"shortcuts":{"AlwaysOnTop":{"hotkey":{"win":true,"ctrl":true,"alt":false,"shift":false,"code":84}},"ColorPicker":{"ActivationShortcut":{"win":true,"ctrl":false,"alt":false,"shift":true,"code":67}}}})";
        const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(sample.data()), sample.size());
        const auto packets = ChunkShortcutsPayload(bytes, 42);
        Assert::IsTrue(packets.size() >= 2);
        for (const auto& pkt : packets)
        {
            Assert::AreEqual<uint32_t>(42u, pkt.Des());
        }
        Assert::IsTrue(packets.front().Type() == PackageType::ShortcutsData);
        Assert::IsTrue(packets.back().Type() == PackageType::ShortcutsDataEnd);
        Assert::AreEqual<uint32_t>(static_cast<uint32_t>(sample.size()), packets.back().PostActionValue());

        ShortcutsAssembler assembler(packets[0]);
        Packet unrelated(PackageType::Heartbeat);
        Assert::IsTrue(assembler.Feed(unrelated) == ShortcutsAssembler::Result::DispatchOther);
        for (size_t i = 1; i + 1 < packets.size(); ++i)
        {
            Assert::IsTrue(assembler.Feed(packets[i]) == ShortcutsAssembler::Result::Appended);
        }
        Assert::IsTrue(assembler.Feed(packets.back()) == ShortcutsAssembler::Result::Done);
        const std::string assembled(reinterpret_cast<const char*>(assembler.Data().data()), assembler.Data().size());
        Assert::AreEqual(sample, assembled);

        // Exact length exceeding assembled size is rejected.
        ShortcutsAssembler badAssembler(packets[0]);
        Packet badEnd(PackageType::ShortcutsDataEnd);
        badEnd.SetPostAction(static_cast<uint32_t>(DATA_SIZE + 1));
        Assert::IsTrue(badAssembler.Feed(badEnd) == ShortcutsAssembler::Result::Aborted);
        Assert::IsFalse(ShouldRouteTo(ID_ALL, 6, false));
        Assert::IsFalse(ShouldRouteTo(ID_ALL, 6, true, 6u));
    }

    TEST_METHOD(IdentificationOverAuthenticatedStream)
    {
        auto [a, b] = CreateMemoryPipe();
        AuthenticatedStream c(std::move(a));
        AuthenticatedStream s(std::move(b));
        AuthError se = AuthError::Transport;
        std::thread t([&] { se = s.Open(TestKey, false, Channel::Message); });
        Assert::IsTrue(c.Open(TestKey, true, Channel::Message) == AuthError::None);
        t.join();
        Assert::IsTrue(se == AuthError::None);
        Assert::IsTrue(WriteMessageFrame(c, MakeHandshakePacket(1111, L"CLIENT"), Magic));
        Assert::IsTrue(WriteMessageFrame(s, MakeHandshakePacket(2222, L"SERVER"), Magic));
        Packet p;
        Assert::IsTrue(ReadMessageFrame(s, Magic, p) == FrameStatus::Ok);
        Assert::IsTrue(ValidateIdentification(p));
        Assert::AreEqual<uint32_t>(1111, p.Src());
        Assert::IsTrue(ReadMessageFrame(c, Magic, p) == FrameStatus::Ok);
        Assert::AreEqual(std::wstring(L"SERVER"), p.MachineName());
    }

    TEST_METHOD(DuplicateRing)
    {
        DuplicateFilter f;
        Packet p(PackageType::Mouse);
        for (int32_t id = 1; id <= 50; ++id)
        {
            p.SetId(id);
            Assert::IsTrue(f.ShouldProcess(p));
        }
        p.SetId(1);
        Assert::IsFalse(f.ShouldProcess(p), L"duplicate within ring");
        p.SetId(50);
        Assert::IsFalse(f.ShouldProcess(p));
        p.SetId(51);
        Assert::IsTrue(f.ShouldProcess(p)); // evicts 1
        p.SetId(1);
        Assert::IsTrue(f.ShouldProcess(p), L"evicted id processed again");
        p.SetId(2);
        Assert::IsTrue(f.ShouldProcess(p), L"2 evicted when 1 was re-added");
        // Exempt types are always processed and not recorded.
        Packet t(PackageType::ClipboardText);
        t.SetId(100);
        Assert::IsTrue(f.ShouldProcess(t));
        Assert::IsTrue(f.ShouldProcess(t));
        Packet m(PackageType::Mouse);
        m.SetId(100);
        Assert::IsTrue(f.ShouldProcess(m), L"exempt id not recorded");
        Packet inv(PackageType::Invalid);
        inv.SetId(999);
        Assert::IsFalse(f.ShouldProcess(inv));
        Packet zero;
        zero.SetId(998);
        Assert::IsFalse(f.ShouldProcess(zero));
    }

    TEST_METHOD(MouseHelpers)
    {
        Assert::IsTrue(IsRelativeMouse(100005, -100003));
        Assert::IsFalse(IsRelativeMouse(100005, 3));
        const auto d = DecodeRelative(100005, -100003);
        Assert::AreEqual<int32_t>(5, d.dx);
        Assert::AreEqual<int32_t>(-3, d.dy);
        const auto e = EncodeRelative(-7, 0);
        Assert::AreEqual<int32_t>(-100007, e.first);
        Assert::AreEqual<int32_t>(100000, e.second);
        Assert::AreEqual<int32_t>(65535, PixelToUniversal(1920, 0, 1920));
        Assert::AreEqual<int32_t>(32767, PixelToUniversal(960, 0, 1920));
        Assert::AreEqual<int32_t>(960, UniversalToPixel(32768, 0, 1920));
        Assert::IsTrue(IsPixelSwitchLocation(300500));
        Assert::IsFalse(IsPixelSwitchLocation(65535));
        Assert::AreEqual<uint32_t>(0x0800, MouseMessageToEventFlags(WM_MOUSEWHEEL_ID));
        Assert::AreEqual<uint32_t>(0, MouseMessageToEventFlags(WM_MOUSEMOVE_ID));
    }
};

TEST_CLASS(ClipboardWireTests)
{
public:
    static Bytes Reassemble(const std::vector<Packet>& packets, size_t& results)
    {
        results = 0;
        if (packets.size() == 1)
            return {};
        SmallClipboardAssembler asmb(packets[0]);
        for (size_t i = 1; i < packets.size(); ++i)
        {
            auto r = asmb.Feed(packets[i]);
            ++results;
            if (r == SmallClipboardAssembler::Result::Done)
                break;
            Assert::IsTrue(r == SmallClipboardAssembler::Result::Appended);
        }
        return asmb.Data();
    }

    TEST_METHOD(SmallClipboardChunking)
    {
        for (size_t n : { size_t{ 0 }, size_t{ 1 }, size_t{ 47 }, size_t{ 48 }, size_t{ 49 }, size_t{ 96 }, size_t{ 1000 } })
        {
            Bytes payload(n);
            for (size_t i = 0; i < n; ++i)
                payload[i] = static_cast<uint8_t>(i * 7 + 1);
            auto packets = ChunkSmallClipboard(payload, PackageType::ClipboardText);
            Assert::AreEqual<size_t>((n + 47) / 48 + 1, packets.size());
            Assert::IsTrue(packets.back().Type() == PackageType::ClipboardDataEnd);
            for (size_t i = 0; i + 1 < packets.size(); ++i)
            {
                Assert::IsTrue(packets[i].Type() == PackageType::ClipboardText);
                Assert::AreEqual<uint32_t>(ID_ALL, packets[i].Des());
                Assert::IsTrue(packets[i].IsBig());
            }
            size_t results = 0;
            Bytes data = Reassemble(packets, results);
            Assert::AreEqual<size_t>(((n + 47) / 48) * 48, data.size());
            Assert::IsTrue(std::equal(payload.begin(), payload.end(), data.begin()));
            for (size_t i = n; i < data.size(); ++i)
                Assert::AreEqual<uint8_t>(0, data[i], L"zero padding / no residue");
        }
    }

    TEST_METHOD(SmallClipboardUnexpectedFramesAbort)
    {
        Bytes payload(10, 0xAA);
        auto packets = ChunkSmallClipboard(payload, PackageType::ClipboardImage);
        SmallClipboardAssembler asmb(packets[0]);
        Assert::IsTrue(asmb.Type() == PackageType::ClipboardImage);
        Packet other(PackageType::Mouse);
        for (int i = 1; i < 100; ++i)
            Assert::IsTrue(asmb.Feed(other) == SmallClipboardAssembler::Result::DispatchOther);
        Assert::IsTrue(asmb.Feed(other) == SmallClipboardAssembler::Result::Aborted);
        Assert::IsTrue(asmb.Feed(packets.back()) == SmallClipboardAssembler::Result::Aborted);
    }

    TEST_METHOD(SmallClipboardSizeLimit)
    {
        Packet chunk(PackageType::ClipboardText);
        SmallClipboardAssembler asmb(chunk);
        size_t appended = 1;
        SmallClipboardAssembler::Result r = SmallClipboardAssembler::Result::Appended;
        while ((r = asmb.Feed(chunk)) == SmallClipboardAssembler::Result::Appended)
            ++appended;
        Assert::IsTrue(r == SmallClipboardAssembler::Result::Aborted);
        Assert::IsTrue(appended * 48 <= SmallClipboardLimit + 48);
        Assert::IsTrue((appended + 1) * 48 > SmallClipboardLimit + 48);
    }

    TEST_METHOD(ClipboardHeaderVector)
    {
        Packet h = MakeClipboardHeader(false, 0x11223344, L"PC-ALPHA", PostAction::Other);
        AssertHex("450000000000000044332211000000000000000000000000000000000000000050432d414c504841202020202020202020202020202020202020202020202020", h.raw);
        Packet push = MakeClipboardHeader(true, 1, L"X", PostAction::Desktop);
        Assert::IsTrue(push.Type() == PackageType::ClipboardPush);
        Assert::AreEqual<uint32_t>(1, push.PostActionValue());
    }

    TEST_METHOD(ClipboardHeaderEvaluation)
    {
        ClipboardHeaderContext ctx;
        ctx.isServer = true;
        ctx.localMachineId = 10;
        ctx.resolveName = [](std::wstring_view n) -> std::optional<uint32_t> {
            if (EqualsIgnoreCase(n, L"PC-ALPHA"))
                return 0x11223344u;
            return std::nullopt;
        };
        ctx.hasMessageConnection = [](uint32_t id) { return id == 0x11223344u; };

        auto d = EvaluateClipboardHeader(MakeClipboardHeader(true, 0x11223344, L"PC-ALPHA", PostAction::Desktop), ctx);
        Assert::IsTrue(d.accept);
        Assert::IsTrue(d.clientPush);
        Assert::IsTrue(d.postAction == PostAction::Desktop);
        Assert::IsFalse(EvaluateClipboardHeader(MakeClipboardHeader(false, 0x99, L"PC-ALPHA"), ctx).accept, L"src/name mismatch");
        Assert::IsFalse(EvaluateClipboardHeader(MakeClipboardHeader(false, 255, L"PC-ALPHA"), ctx).accept);
        Assert::IsFalse(EvaluateClipboardHeader(MakeClipboardHeader(false, 10, L"PC-ALPHA"), ctx).accept, L"src == local");

        ctx.isServer = false;
        ctx.expectedRemoteName = L"pc-alpha";
        Assert::IsFalse(EvaluateClipboardHeader(MakeClipboardHeader(true, 0x11223344, L"PC-ALPHA"), ctx).accept, L"client never accepts push");
        Assert::IsTrue(EvaluateClipboardHeader(MakeClipboardHeader(false, 0x11223344, L"PC-ALPHA"), ctx).accept);
        ctx.expectedRemoteName = L"PC-BETA";
        Assert::IsFalse(EvaluateClipboardHeader(MakeClipboardHeader(false, 0x11223344, L"PC-ALPHA"), ctx).accept);
        ctx.expectedRemoteName = L"PC-ALPHA";
        ctx.hasMessageConnection = [](uint32_t) { return false; };
        Assert::IsFalse(EvaluateClipboardHeader(MakeClipboardHeader(false, 0x11223344, L"PC-ALPHA"), ctx).accept);
    }

    TEST_METHOD(DataHeaderVectorAndParse)
    {
        auto h = EncodeDataHeader(5, L"text");
        AssertHex("35002a00740065007800740000000000", std::span<const uint8_t>(h).first(16));
        for (size_t i = 16; i < h.size(); ++i)
            Assert::AreEqual<uint8_t>(0, h[i]);
        auto d = ParseDataHeader(h);
        Assert::IsTrue(d.has_value());
        Assert::AreEqual<int64_t>(5, d->length);
        Assert::IsTrue(d->IsText());

        auto path = ParseDataHeader(EncodeDataHeader(1234, L"C:\\dir\\file.txt"));
        Assert::AreEqual(std::wstring(L"C:\\dir\\file.txt"), path->name);
        auto notice = ParseDataHeader(EncodeDataHeader(0, FolderNotSupportedNotice(L"C:\\x\\dir")));
        Assert::AreEqual(std::wstring(L"C:\\x\\dir - Folder is not supported, zip it first!"), notice->name);
        Assert::AreEqual<int64_t>(0, notice->length);

        auto raw = [](std::wstring_view s) {
            std::array<uint8_t, DataHeaderSize> b{};
            for (size_t i = 0; i < s.size(); ++i)
            {
                b[i * 2] = static_cast<uint8_t>(s[i]);
                b[i * 2 + 1] = static_cast<uint8_t>(s[i] >> 8);
            }
            return b;
        };
        Assert::IsFalse(ParseDataHeader(raw(L"5text")).has_value(), L"missing *");
        Assert::IsFalse(ParseDataHeader(raw(L"-5*text")).has_value(), L"negative");
        Assert::IsFalse(ParseDataHeader(raw(L"abc*text")).has_value(), L"non-numeric");
        Assert::IsFalse(ParseDataHeader(raw(L"*text")).has_value(), L"empty length");
        Assert::IsFalse(ParseDataHeader(raw(L"104857601*image")).has_value(), L"oversize");
        Assert::IsTrue(ParseDataHeader(raw(L"104857600*image")).has_value());
        Assert::IsFalse(ParseDataHeader(raw(L"99999999999999999999999*x")).has_value(), L"overflow");
    }

    TEST_METHOD(PathSanitization)
    {
        Assert::AreEqual(std::wstring(L"file.txt"), *SanitizeReceivedFileName(L"C:\\dir\\file.txt"));
        Assert::AreEqual(std::wstring(L"a.png"), *SanitizeReceivedFileName(L"\\\\server\\share/a.png"));
        Assert::IsFalse(SanitizeReceivedFileName(L"C:\\dir\\").has_value());
        Assert::IsFalse(SanitizeReceivedFileName(L"C:\\dir\\..").has_value());
        Assert::IsFalse(SanitizeReceivedFileName(L".").has_value());
        Assert::IsFalse(SanitizeReceivedFileName(L"C:\\x\\a?b").has_value());
        Assert::IsFalse(SanitizeReceivedFileName(L"C:a:b").has_value());
        Assert::IsFalse(SanitizeReceivedFileName(L"C:\\x\\con").has_value());
        Assert::IsFalse(SanitizeReceivedFileName(L"C:\\x\\NUL.txt").has_value());
        Assert::IsFalse(SanitizeReceivedFileName(L"C:\\x\\com1.log").has_value());
        Assert::IsTrue(SanitizeReceivedFileName(L"C:\\x\\com10.log").has_value());
        Assert::IsTrue(SanitizeReceivedFileName(L"C:\\x\\console.txt").has_value());
        Assert::AreEqual(std::wstring(L"D:\\Desk\\MouseWithoutBorders"), ReceivedFileDirectory(L"D:\\Desk", PostAction::Desktop));
        Assert::AreEqual(std::wstring(L"D:\\Desk\\MouseWithoutBorders\\ScreenCaptures"), ReceivedFileDirectory(L"D:\\Desk\\", PostAction::Other));
    }
};

TEST_CLASS(DeflateTests)
{
public:
    TEST_METHOD(StoreRoundTrip)
    {
        AssertHex("010000ffff", deflate_store({}));
        for (size_t n : { size_t{ 0 }, size_t{ 1 }, size_t{ 65535 }, size_t{ 65536 }, size_t{ 200000 } })
        {
            Bytes x(n);
            for (size_t i = 0; i < n; ++i)
                x[i] = static_cast<uint8_t>((i * 31) ^ (i >> 8));
            auto back = inflate(deflate_store(x));
            Assert::IsTrue(back.has_value());
            Assert::IsTrue(*back == x);
        }
    }

    TEST_METHOD(FixedHuffmanVector)
    {
        auto r = inflate(Hex("f348cdc9c90700"));
        Assert::IsTrue(r.has_value());
        Assert::AreEqual(std::string("Hello"), std::string(r->begin(), r->end()));
        auto t = inflate(Hex("f348cdc9c90700000000"));
        Assert::IsTrue(t.has_value());
        Assert::AreEqual(std::string("Hello"), std::string(t->begin(), t->end()));
    }

    TEST_METHOD(DynamicHuffmanVector)
    {
        // zlib (raw, level 9) output with BTYPE=10 for 20 generated lines.
        const Bytes blob = Hex("ad944b0ec2300c44f79cc247a8933634b063cf0e8935d0400ba581b4e1777a40716e30eb484fce8c9ffb6e70542c68d33abac7ee70a17df0cf818efe45e778bd8de41f2ed0f47bee779f3735feb4a4b58fa3a36d37b53e4eb4f2a17161a462d6ff610c8171822908ac4c300d81d9042b31df3489564168aa4a3403a169996d8ee94072ab213423955a08ad966d638c085c6415402ea83c1f46072e253dd6a025966e19248595cd639016d90b3620cdf27c1835549df3c3c8a155eed7820e01cfbe");
        Assert::AreEqual(2, (blob[0] >> 1) & 3);
        std::string expected;
        for (int i = 0; i < 20; ++i)
            expected += "line " + std::to_string(i) + ": The quick brown fox jumps over the lazy dog; Mouse Without Borders " + std::to_string(i * i) + "\n";
        auto r = inflate(blob);
        Assert::IsTrue(r.has_value());
        Assert::AreEqual(expected, std::string(r->begin(), r->end()));
        Bytes truncated(blob.begin(), blob.end() - 10);
        Assert::IsFalse(inflate(truncated).has_value());
    }
    TEST_METHOD(TruncatedAndMalformed)
    {
        Assert::IsFalse(inflate(Hex("f348cd")).has_value());
        Assert::IsFalse(inflate({}).has_value());
        Assert::IsFalse(inflate(Hex("010500faff4142")).has_value(), L"stored block shorter than LEN");
        Assert::IsFalse(inflate(Hex("010500fbff4142434445")).has_value(), L"NLEN mismatch");
        Assert::IsFalse(inflate(Hex("07")).has_value(), L"BTYPE=11");
        Assert::IsFalse(inflate(Hex("000000ffff")).has_value(), L"non-final block then EOF");
        // Output cap.
        Bytes big(1000, 'a');
        Assert::IsFalse(inflate(deflate_store(big), 999).has_value());
        Assert::IsTrue(inflate(deflate_store(big), 1000).has_value());
    }

    TEST_METHOD(TextFormatsRoundTrip)
    {
        TextClipboard c;
        c.unicodeText = L"Hello, 세계!";
        c.rtf = L"{\\rtf1 hi}";
        c.html = L"<b>hi</b>";
        Bytes blob = EncodeTextClipboard(c);
        auto back = DecodeTextClipboard(blob);
        Assert::IsTrue(back.has_value());
        Assert::IsTrue(*back == c);

        // Via small-clipboard padding (trailing zero bytes after the final block).
        auto packets = ChunkSmallClipboard(blob, PackageType::ClipboardText);
        SmallClipboardAssembler a(packets[0]);
        for (size_t i = 1; i < packets.size(); ++i)
            a.Feed(packets[i]);
        auto padded = DecodeTextClipboard(a.Data());
        Assert::IsTrue(padded.has_value());
        Assert::IsTrue(*padded == c);

        TextClipboard only;
        only.unicodeText = L"plain";
        Assert::AreEqual(std::wstring(L"TXTplain{4CFF57F7-BEDD-43d5-AE8F-27A61E886F2F}"), BuildTextFormatString(only));
        Assert::IsTrue(*DecodeTextClipboard(EncodeTextClipboard(only)) == only);
    }

    TEST_METHOD(TextFormatParseRules)
    {
        const std::wstring sep(TextFormatSeparator);
        auto c = ParseTextFormatString(L"untagged" + sep + L"rtf{x}" + sep + sep + L"\0\0" + sep);
        Assert::AreEqual(std::wstring(L"untagged"), *c.unicodeText);
        Assert::AreEqual(std::wstring(L"{x}"), *c.rtf);
        Assert::IsFalse(c.html.has_value());
        auto d = ParseTextFormatString(L"HTM<p>" + sep + L"untagged-not-first" + sep);
        Assert::IsFalse(d.unicodeText.has_value());
        Assert::AreEqual(std::wstring(L"<p>"), *d.html);
    }
};

TEST_CLASS(MachineTests)
{
public:
    TEST_METHOD(PoolParseSerialize)
    {
        auto empty = MachinePool::Parse(L":,:,:,:");
        for (const auto& m : empty.Slots())
            Assert::IsTrue(m.Empty());
        Assert::AreEqual(std::wstring(L":,:,:,:"), empty.Serialize());

        auto p = MachinePool::Parse(L"PC-A:123,PC-B:456,:,:");
        Assert::AreEqual(std::wstring(L"PC-A:123,PC-B:456,:,:"), p.Serialize());
        Assert::AreEqual<uint32_t>(456, *p.ResolveId(L" pc-b "));
        Assert::AreEqual(std::wstring(L"PC-A"), *p.ResolveName(123));
        Assert::IsFalse(p.ResolveId(L"PC-C").has_value());

        auto lenient = MachinePool::Parse(L"PC-A,PC-B:x");
        Assert::AreEqual<uint32_t>(0, *lenient.ResolveId(L"PC-A"));
        Assert::AreEqual<uint32_t>(0, *lenient.ResolveId(L"PC-B"));
        Assert::AreEqual(std::wstring(L"PC-A:0,PC-B:0,:,:"), lenient.Serialize());
        Assert::AreEqual(std::wstring(L":,:,:,:"), MachinePool::Parse(L"").Serialize());
    }

    TEST_METHOD(PoolLearn)
    {
        MachinePool p;
        Assert::IsTrue(p.Learn(L"A", 1, 0) == MachinePool::LearnResult::Added);
        Assert::IsTrue(p.Learn(L"B", 2, 0) == MachinePool::LearnResult::Added);
        Assert::IsTrue(p.Learn(L"a", 11, 5) == MachinePool::LearnResult::Updated);
        Assert::AreEqual<uint32_t>(11, *p.ResolveId(L"A"));
        Assert::IsTrue(p.Learn(L"C", 3, 0) == MachinePool::LearnResult::Added);
        Assert::IsTrue(p.Learn(L"D", 4, 0) == MachinePool::LearnResult::Added);
        Assert::IsTrue(p.Learn(L"E", 5, 0) == MachinePool::LearnResult::Rejected, L"the 5th machine");
        Assert::IsTrue(p.Remove(3));
        Assert::IsTrue(p.Learn(L"E", 5, 0) == MachinePool::LearnResult::Added);
        Assert::AreEqual(std::wstring(L"A:11,B:2,E:5,D:4"), p.Serialize());
        Assert::AreEqual<size_t>(3, p.RemoveDead(HEARTBEAT_TIMEOUT_MS + 6, L"B"));
        Assert::AreEqual(std::wstring(L":,B:2,:,:"), p.Serialize());
        const uint32_t id = GenerateMachineId();
        Assert::IsTrue(id >= 1 && id <= 0x7FFFFFFF && id != 255);
    }

    TEST_METHOD(NeighboursOneRow)
    {
        MachineMatrix m;
        m.slots = { L"A", L"B", L"", L"D" };
        m.oneRow = true;
        m.circle = false;
        Assert::AreEqual(std::wstring(L"B"), *NeighbourName(m, L"A", Direction::Right));
        Assert::AreEqual(std::wstring(L"D"), *NeighbourName(m, L"B", Direction::Right));
        Assert::IsFalse(NeighbourName(m, L"D", Direction::Right).has_value());
        Assert::IsFalse(NeighbourName(m, L"A", Direction::Left).has_value());
        Assert::AreEqual(std::wstring(L"B"), *NeighbourName(m, L"D", Direction::Left));
        Assert::IsFalse(NeighbourName(m, L"A", Direction::Up).has_value());
        Assert::IsFalse(NeighbourName(m, L"A", Direction::Down).has_value());
        m.circle = true;
        Assert::AreEqual(std::wstring(L"A"), *NeighbourName(m, L"D", Direction::Right));
        Assert::AreEqual(std::wstring(L"D"), *NeighbourName(m, L"A", Direction::Left));
        Assert::IsFalse(NeighbourName(m, L"A", Direction::Down).has_value());
        MachineMatrix solo;
        solo.slots = { L"", L"S", L"", L"" };
        solo.circle = true;
        Assert::IsFalse(NeighbourName(solo, L"S", Direction::Right).has_value());
        Assert::IsFalse(NeighbourName(solo, L"S", Direction::Left).has_value());
    }

    TEST_METHOD(NeighboursTwoRows)
    {
        MachineMatrix m;
        m.slots = { L"A", L"B", L"C", L"D" };
        m.oneRow = false;
        m.circle = false;
        auto n = [&](size_t from, Direction d) { return NeighbourSlot(m, from, d); };
        Assert::AreEqual<size_t>(1, *n(0, Direction::Right));
        Assert::AreEqual<size_t>(3, *n(2, Direction::Right));
        Assert::IsFalse(n(1, Direction::Right).has_value());
        Assert::IsFalse(n(3, Direction::Right).has_value());
        Assert::AreEqual<size_t>(0, *n(1, Direction::Left));
        Assert::AreEqual<size_t>(2, *n(3, Direction::Left));
        Assert::IsFalse(n(0, Direction::Left).has_value());
        Assert::AreEqual<size_t>(2, *n(0, Direction::Down));
        Assert::AreEqual<size_t>(3, *n(1, Direction::Down));
        Assert::IsFalse(n(2, Direction::Down).has_value());
        Assert::AreEqual<size_t>(0, *n(2, Direction::Up));
        Assert::AreEqual<size_t>(1, *n(3, Direction::Up));
        Assert::IsFalse(n(0, Direction::Up).has_value());
        m.circle = true;
        Assert::AreEqual<size_t>(0, *n(1, Direction::Right));
        Assert::AreEqual<size_t>(2, *n(3, Direction::Right));
        Assert::AreEqual<size_t>(1, *n(0, Direction::Left));
        Assert::AreEqual<size_t>(3, *n(2, Direction::Left));
        Assert::AreEqual<size_t>(0, *n(2, Direction::Down));
        Assert::AreEqual<size_t>(1, *n(3, Direction::Down));
        Assert::AreEqual<size_t>(2, *n(0, Direction::Up));
        Assert::AreEqual<size_t>(3, *n(1, Direction::Up));
        m.slots[3].clear();
        Assert::IsFalse(n(2, Direction::Right).has_value(), L"empty target");
        Assert::IsFalse(n(1, Direction::Down).has_value(), L"empty target");
    }

    TEST_METHOD(MatrixPackets)
    {
        MachineMatrix m;
        m.slots = { L"A", L"B", L"", L"D" };
        m.oneRow = false;
        m.circle = true;
        auto packets = EncodeMatrixPackets(m);
        for (size_t i = 0; i < 4; ++i)
        {
            Assert::AreEqual<int32_t>(0x80 | 2 | 4, packets[i].TypeValue());
            Assert::AreEqual<uint32_t>(static_cast<uint32_t>(i + 1), packets[i].Src());
            Assert::AreEqual<uint32_t>(ID_ALL, packets[i].Des());
            Assert::IsTrue(packets[i].IsBig());
        }
        Assert::AreEqual<int32_t>(0x80, MatrixPacketType(true, false));
        MachineMatrix r;
        Assert::IsTrue(ApplyMatrixPacket(r, packets[0]) == MatrixApplyResult::Updated);
        Assert::IsTrue(ApplyMatrixPacket(r, packets[1]) == MatrixApplyResult::Updated);
        Assert::IsTrue(ApplyMatrixPacket(r, packets[2]) == MatrixApplyResult::Updated);
        Assert::IsTrue(ApplyMatrixPacket(r, packets[3]) == MatrixApplyResult::Completed);
        Assert::IsTrue(r == m);
        Packet bad = packets[0];
        bad.SetSrc(5);
        Assert::IsTrue(ApplyMatrixPacket(r, bad) == MatrixApplyResult::Ignored);
        bad.SetSrc(0);
        Assert::IsTrue(ApplyMatrixPacket(r, bad) == MatrixApplyResult::Ignored);
    }

    TEST_METHOD(EnsureInMatrixAndSync)
    {
        MachineMatrix server;
        server.slots = { L"SERVER-PC", L"", L"", L"" };
        server.oneRow = true;
        server.circle = false;

        // Blank and existing names (case-insensitive) do not modify the matrix.
        Assert::IsFalse(mwbrt::EnsureInMatrix(server, L""));
        Assert::IsFalse(mwbrt::EnsureInMatrix(server, L"   "));
        Assert::IsFalse(mwbrt::EnsureInMatrix(server, L"server-pc"));

        // Newly identified client is added to the first empty slot.
        Assert::IsTrue(mwbrt::EnsureInMatrix(server, L" CLIENT-PC "));
        Assert::AreEqual(std::wstring(L"CLIENT-PC"), server.slots[1]);
        Assert::IsFalse(mwbrt::EnsureInMatrix(server, L"client-pc"));

        // Broadcast from server syncs client layout so both sides agree on neighbours.
        MachineMatrix client;
        client.slots = { L"CLIENT-PC", L"SERVER-PC", L"", L"" };
        const auto packets = EncodeMatrixPackets(server);
        MachineMatrix received;
        for (size_t i = 0; i < MAX_MACHINE; ++i)
        {
            const auto res = ApplyMatrixPacket(received, packets[i]);
            Assert::IsTrue(res == (i + 1 == MAX_MACHINE ? MatrixApplyResult::Completed : MatrixApplyResult::Updated));
        }
        client = received;
        Assert::IsTrue(client == server);
        Assert::AreEqual(std::wstring(L"CLIENT-PC"), *NeighbourName(server, L"SERVER-PC", Direction::Right));
        Assert::AreEqual(std::wstring(L"SERVER-PC"), *NeighbourName(client, L"CLIENT-PC", Direction::Left));

        // Full matrix rejects a 5th machine.
        Assert::IsTrue(mwbrt::EnsureInMatrix(server, L"PC-3"));
        Assert::IsTrue(mwbrt::EnsureInMatrix(server, L"PC-4"));
        Assert::IsFalse(mwbrt::EnsureInMatrix(server, L"PC-5"));
    }

    TEST_METHOD(Name2Ip)
    {
        const std::wstring map = L"PC-A 10.0.0.1\r\npc-b   192.168.1.2\r\n\r\nbroken\r\n";
        Assert::AreEqual(std::wstring(L"10.0.0.1"), *LookupName2Ip(map, L"pc-a"));
        Assert::AreEqual(std::wstring(L"192.168.1.2"), *LookupName2Ip(map, L"PC-B"));
        Assert::IsFalse(LookupName2Ip(map, L"broken").has_value());
    }
};

TEST_CLASS(SessionPolicyTests)
{
public:
    TEST_METHOD(TruthTable)
    {
        Assert::IsTrue(IsSessionAllowed(1, 1, false));
        Assert::IsFalse(IsSessionAllowed(2, 1, false));
        Assert::IsTrue(IsSessionAllowed(2, 1, true));
        Assert::IsFalse(IsSessionAllowed(-1, -1, true));

        for (bool debug : { false, true })
            for (bool setting : { false, true })
                for (bool env : { false, true })
                    for (bool service : { false, true })
                        for (bool system : { false, true })
                            for (int desk = 0; desk < 3; ++desk)
                            {
                                SessionPolicyInputs in;
                                in.debugBuild = debug;
                                in.settingAllowNonConsole = setting;
                                in.envAllowNonConsole = env;
                                in.serviceMode = service;
                                in.runningAsSystem = system;
                                in.desktopName = desk == 0 ? L"default" : desk == 1 ? L"Default" : L"Winlogon";
                                const bool expected = debug && (setting || env) && !service && !system && desk != 2;
                                Assert::AreEqual(expected, AllowNonConsoleSessions(in));
                            }
    }
};

TEST_CLASS(SettingsTests)
{
public:
    TEST_METHOD(DefaultsOnEmptyOrMissing)
    {
        const MwbSettings defaults;
        Assert::IsTrue(SettingsStore::LoadFromJson("").settings == defaults);
        Assert::IsTrue(SettingsStore::LoadFromJson("{not json").settings == defaults);
        Assert::IsTrue(SettingsStore::LoadFromJson("[]").settings == defaults);
        Assert::IsTrue(SettingsStore::LoadFromFile(L"Z:\\definitely\\missing\\settings.json").settings == defaults);
        Assert::AreEqual(15100, defaults.tcpPort);
        Assert::AreEqual(std::wstring(L":,:,:,:"), defaults.machinePool);
        Assert::AreEqual(69, defaults.toggleEasyMouseShortcut.code);
        Assert::IsTrue(defaults.toggleEasyMouseShortcut.win && defaults.toggleEasyMouseShortcut.ctrl && defaults.toggleEasyMouseShortcut.alt);
        Assert::AreEqual(0, defaults.switch2AllPCShortcut.code);
        Assert::AreEqual(112, defaults.hotKeySwitchMachine);

        // Mistyped values fall back to defaults.
        auto s = SettingsStore::LoadFromJson(R"({"properties":{"WrapMouse":{"value":"yes"},"TCPPort":{"value":true},"MachinePool":5,"EasyMouse":{"value":2}}})");
        Assert::IsTrue(s.settings.wrapMouse);
        Assert::AreEqual(15100, s.settings.tcpPort);
        Assert::AreEqual(std::wstring(L":,:,:,:"), s.settings.machinePool);
        Assert::AreEqual(2, s.settings.easyMouse);
    }

    TEST_METHOD(RoundTripPreservesUnknownKeys)
    {
        const char* text = R"({"name":"MouseWithoutBorders","version":"1.1","extraTop":[1,2,{"x":null}],"properties":{
            "SecurityKey":{"value":"MwbEncryptionTestKey1234"},"MachineMatrixString":["A","B","",""],
            "CustomUnknown":{"value":"keep me","nested":{"n":1.5}},"ToggleEasyMouseShortcut":{"win":false,"ctrl":true,"alt":false,"shift":true,"code":81,"key":"Q"},
            "EasyMouseFullscreenSwitchBlockExcludedApps":{"value":["game.exe"]},"MachineID":{"value":123456789},"UseService":{"value":true}}})";
        auto s = SettingsStore::LoadFromJson(text);
        Assert::AreEqual(std::wstring(L"MwbEncryptionTestKey1234"), s.settings.securityKey);
        Assert::AreEqual<size_t>(4, s.settings.machineMatrixString.size());
        Assert::AreEqual(std::wstring(L"B"), s.settings.machineMatrixString[1]);
        Assert::AreEqual(81, s.settings.toggleEasyMouseShortcut.code);
        Assert::IsTrue(s.settings.toggleEasyMouseShortcut.shift);
        Assert::IsFalse(s.settings.toggleEasyMouseShortcut.win);
        Assert::AreEqual(std::wstring(L"game.exe"), s.settings.easyMouseFullscreenSwitchBlockExcludedApps.at(0));
        Assert::AreEqual<int64_t>(123456789, s.settings.machineId);
        Assert::IsFalse(s.settings.useService, L"forced false");

        s.settings.tcpPort = 16000;
        const std::string out = s.ToJson();
        auto doc = json::Parse(out);
        Assert::IsTrue(doc.has_value());
        Assert::IsNotNull(doc->Find("extraTop"));
        const json::Value* props = doc->Find("properties");
        const json::Value* custom = props->Find("CustomUnknown");
        Assert::IsNotNull(custom);
        Assert::AreEqual(std::string("keep me"), custom->Find("value")->AsString());
        Assert::AreEqual(1.5, custom->Find("nested")->Find("n")->AsDouble());
        Assert::IsTrue(props->Find("MachineMatrixString")->IsArray());
        Assert::AreEqual<int64_t>(16000, *props->Find("TCPPort")->Find("value")->AsInt());

        auto again = SettingsStore::LoadFromJson(out);
        Assert::IsTrue(again.settings == s.settings);
        Assert::AreEqual(out, again.ToJson());

        // File round trip (atomic writer).
        wchar_t tmp[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tmp);
        const std::wstring path = std::wstring(tmp) + L"mwb-unittest-" + std::to_wstring(GetCurrentProcessId()) + L"\\sub\\settings.json";
        Assert::IsTrue(s.SaveToFile(path));
        Assert::IsTrue(s.SaveToFile(path), L"replace existing");
        auto loaded = SettingsStore::LoadFromFile(path);
        Assert::IsTrue(loaded.loadedFromFile);
        Assert::IsTrue(loaded.settings == s.settings);
        Assert::AreEqual(out, loaded.ToJson());
        Assert::AreEqual<DWORD>(INVALID_FILE_ATTRIBUTES, GetFileAttributesW((path + L".tmp").c_str()));
        DeleteFileW(path.c_str());
    }

    TEST_METHOD(LegacyHotkeyMigration)
    {
        const char* text = R"({"name":"MouseWithoutBorders","version":"1.0","properties":{
            "HotKeyToggleEasyMouse":{"value":69},"HotKeyLockMachine":{"value":112},"HotKeyReconnect":{"value":82},
            "HotKeySwitch2AllPC":{"value":0},"Other":{"value":1}}})";
        auto s = SettingsStore::LoadFromJson(text);
        Assert::IsTrue(s.migratedFromLegacy);
        const auto& t = s.settings.toggleEasyMouseShortcut;
        Assert::IsTrue(t.ctrl && t.alt && !t.win && !t.shift);
        Assert::AreEqual(69, t.code);
        Assert::IsTrue(s.settings.lockMachineShortcut == HotkeySettings::Unassigned());
        Assert::AreEqual(82, s.settings.reconnectShortcut.code);
        Assert::IsTrue(s.settings.reconnectShortcut.ctrl && s.settings.reconnectShortcut.alt && !s.settings.reconnectShortcut.win);
        Assert::IsTrue(s.settings.switch2AllPCShortcut == HotkeySettings::Unassigned());

        auto doc = json::Parse(s.ToJson());
        Assert::AreEqual(std::string("1.1"), doc->Find("version")->AsString());
        const json::Value* props = doc->Find("properties");
        Assert::IsNull(props->Find("HotKeyToggleEasyMouse"));
        Assert::IsNull(props->Find("HotKeyLockMachine"));
        Assert::IsNull(props->Find("HotKeyReconnect"));
        Assert::IsNull(props->Find("HotKeySwitch2AllPC"));
        Assert::IsNotNull(props->Find("Other"));
        const json::Value* hk = props->Find("ToggleEasyMouseShortcut");
        Assert::AreEqual<int64_t>(69, *hk->Find("code")->AsInt());
        Assert::IsTrue(hk->Find("ctrl")->AsBool());
        Assert::IsFalse(hk->Find("win")->AsBool());
        Assert::AreEqual(std::string("E"), hk->Find("key")->AsString());

        // Legacy keys under version 1.1 also migrate.
        auto s2 = SettingsStore::LoadFromJson(R"({"version":"1.1","properties":{"HotKeyLockMachine":{"value":76}}})");
        Assert::IsTrue(s2.migratedFromLegacy);
        Assert::AreEqual(76, s2.settings.lockMachineShortcut.code);
        Assert::IsFalse(s2.settings.lockMachineShortcut.win);
    }

    TEST_METHOD(SwitchMachineShortcutsDefaultsFallbackAndRoundTrip)
    {
        // Defaults: Ctrl+Alt+F1..F4.
        const MwbSettings defaults;
        for (size_t i = 0; i < SwitchMachineShortcutCount; ++i)
        {
            const auto& hk = defaults.switchMachineShortcuts[i];
            Assert::IsFalse(hk.win);
            Assert::IsTrue(hk.ctrl);
            Assert::IsTrue(hk.alt);
            Assert::IsFalse(hk.shift);
            Assert::AreEqual(0x70 + static_cast<int>(i), hk.code);
        }

        // Absent per-slot keys derive from legacy HotKeySwitchMachine.
        auto fromLegacy = SettingsStore::LoadFromJson(R"({"properties":{"HotKeySwitchMachine":{"value":116}}})");
        for (size_t i = 0; i < SwitchMachineShortcutCount; ++i)
        {
            Assert::AreEqual(116 + static_cast<int>(i), fromLegacy.settings.switchMachineShortcuts[i].code);
            Assert::IsTrue(fromLegacy.settings.switchMachineShortcuts[i].ctrl && fromLegacy.settings.switchMachineShortcuts[i].alt);
        }

        // Legacy HotKeySwitchMachine <= 0 disables all when explicit keys are absent.
        auto disabledLegacy = SettingsStore::LoadFromJson(R"({"properties":{"HotKeySwitchMachine":{"value":0}}})");
        for (size_t i = 0; i < SwitchMachineShortcutCount; ++i)
        {
            Assert::IsTrue(disabledLegacy.settings.switchMachineShortcuts[i] == HotkeySettings::Unassigned());
        }

        // Explicit per-slot shortcuts override fallback and round-trip through JSON.
        auto custom = SettingsStore::LoadFromJson(R"({"properties":{
            "SwitchToMachine1Shortcut":{"win":true,"ctrl":false,"alt":true,"shift":false,"code":49,"key":"1"},
            "SwitchToMachine2Shortcut":{"win":false,"ctrl":false,"alt":false,"shift":false,"code":0,"key":""}}})");
        Assert::IsTrue(custom.settings.switchMachineShortcuts[0].win && custom.settings.switchMachineShortcuts[0].alt);
        Assert::AreEqual(49, custom.settings.switchMachineShortcuts[0].code);
        Assert::IsTrue(custom.settings.switchMachineShortcuts[1] == HotkeySettings::Unassigned());
        Assert::AreEqual(0x72, custom.settings.switchMachineShortcuts[2].code);
        Assert::AreEqual(0x73, custom.settings.switchMachineShortcuts[3].code);

        const std::string jsonOut = custom.ToJson();
        auto reloaded = SettingsStore::LoadFromJson(jsonOut);
        Assert::IsTrue(reloaded.settings.switchMachineShortcuts == custom.settings.switchMachineShortcuts);
        auto doc = json::Parse(jsonOut);
        const json::Value* props = doc->Find("properties");
        Assert::AreEqual(std::string("F3"), props->Find("SwitchToMachine3Shortcut")->Find("key")->AsString());
    }

    TEST_METHOD(CycleMachineShortcutDefaultsRoundTripAndTargetOrder)
    {
        // Default: unassigned.
        const MwbSettings defaults;
        Assert::IsTrue(defaults.cycleMachineShortcut == HotkeySettings::Unassigned());

        // Round-trip through JSON with Ctrl+Alt+Space and OEM key display formatting.
        auto custom = SettingsStore::LoadFromJson(R"({"properties":{
            "CycleMachineShortcut":{"win":false,"ctrl":true,"alt":true,"shift":false,"code":32,"key":""}}})");
        Assert::IsFalse(custom.settings.cycleMachineShortcut.win);
        Assert::IsTrue(custom.settings.cycleMachineShortcut.ctrl);
        Assert::IsTrue(custom.settings.cycleMachineShortcut.alt);
        Assert::IsFalse(custom.settings.cycleMachineShortcut.shift);
        Assert::AreEqual(32, custom.settings.cycleMachineShortcut.code);

        const std::string jsonOut = custom.ToJson();
        auto doc = json::Parse(jsonOut);
        Assert::AreEqual(std::string("Space"), doc->Find("properties")->Find("CycleMachineShortcut")->Find("key")->AsString());
        auto reloaded = SettingsStore::LoadFromJson(jsonOut);
        Assert::IsTrue(reloaded.settings.cycleMachineShortcut == custom.settings.cycleMachineShortcut);

        // NextCycleMachineTarget: no connected peers -> nullopt.
        MachineMatrix matrix;
        matrix.slots = { L"PC-A", L"PC-B", L"PC-C", L"PC-D" };
        Assert::IsFalse(mwbrt::NextCycleMachineTarget(matrix, L"PC-A", 1, 1, {}).has_value());

        // 2 PCs wrap around.
        const std::vector<std::pair<std::wstring, uint32_t>> twoPeers{ { L"PC-B", 2 } };
        Assert::AreEqual<uint32_t>(2, *mwbrt::NextCycleMachineTarget(matrix, L"PC-A", 1, 1, twoPeers));
        Assert::AreEqual<uint32_t>(1, *mwbrt::NextCycleMachineTarget(matrix, L"PC-A", 1, 2, twoPeers));

        // des == 0 treated as local.
        Assert::AreEqual<uint32_t>(2, *mwbrt::NextCycleMachineTarget(matrix, L"PC-A", 1, 0, twoPeers));

        // 4 PCs wrap around; offline slot skipped; duplicate slot deduplicated.
        matrix.slots = { L"PC-A", L"PC-OFFLINE", L"PC-B", L"pc-b" };
        const std::vector<std::pair<std::wstring, uint32_t>> threePeers{ { L"PC-B", 2 }, { L"PC-C", 3 }, { L"PC-D", 4 } };
        // Candidates: [1 (PC-A), 2 (PC-B), 3 (PC-C unplaced), 4 (PC-D unplaced)].
        Assert::AreEqual<uint32_t>(2, *mwbrt::NextCycleMachineTarget(matrix, L"PC-A", 1, 1, threePeers));
        Assert::AreEqual<uint32_t>(3, *mwbrt::NextCycleMachineTarget(matrix, L"PC-A", 1, 2, threePeers));
        Assert::AreEqual<uint32_t>(4, *mwbrt::NextCycleMachineTarget(matrix, L"PC-A", 1, 3, threePeers));
        Assert::AreEqual<uint32_t>(1, *mwbrt::NextCycleMachineTarget(matrix, L"PC-A", 1, 4, threePeers));

        // ID_ALL exits back to local control.
        Assert::AreEqual<uint32_t>(1, *mwbrt::NextCycleMachineTarget(matrix, L"PC-A", 1, ID_ALL, threePeers));
    }

    TEST_METHOD(JsonParser)
    {
        auto v = json::Parse(R"( {"a":"\u00e9\ud83d\ude00\n","b":[true,false,null,-1.25e2,9007199254740993]} )");
        Assert::IsTrue(v.has_value());
        Assert::AreEqual(std::string("\xC3\xA9\xF0\x9F\x98\x80\n"), v->Find("a")->AsString());
        Assert::AreEqual(-125.0, v->Find("b")->AsArray()[3].AsDouble());
        Assert::AreEqual<int64_t>(9007199254740993LL, *v->Find("b")->AsArray()[4].AsInt());
        Assert::IsFalse(json::Parse("{\"a\":}").has_value());
        Assert::IsFalse(json::Parse("[1,]").has_value());
        Assert::IsFalse(json::Parse("\"unterminated").has_value());
        Assert::IsFalse(json::Parse(std::string(200, '[')).has_value());
    }
};
