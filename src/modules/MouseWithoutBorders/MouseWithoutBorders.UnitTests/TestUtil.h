#pragma once

#include <Windows.h>

#include "CppUnitTest.h"

#include <MouseWithoutBordersLib.h>

#include <mutex>
#include <thread>

namespace mwbtest
{
    using namespace Microsoft::VisualStudio::CppUnitTestFramework;

    inline mwb::Bytes Hex(std::string_view hex)
    {
        auto b = mwb::FromHex(hex);
        Assert::IsTrue(b.has_value(), L"bad hex literal");
        return *b;
    }

    inline void AssertHex(std::string_view expectedHex, std::span<const uint8_t> actual, const wchar_t* message = nullptr)
    {
        const std::string exp(expectedHex);
        const std::string act = mwb::ToHex(actual);
        Assert::AreEqual(exp, act, message);
    }

    constexpr mwb::Challenge Seq32(uint8_t start)
    {
        mwb::Challenge c{};
        for (size_t i = 0; i < c.size(); ++i)
            c[i] = static_cast<uint8_t>(start + i);
        return c;
    }

    // Records everything written through it.
    class TapStream final : public mwb::IByteStream
    {
    public:
        TapStream(std::unique_ptr<mwb::IByteStream> inner, std::shared_ptr<mwb::Bytes> sink, std::shared_ptr<std::mutex> lock) :
            m_inner(std::move(inner)), m_sink(std::move(sink)), m_lock(std::move(lock))
        {
        }
        ptrdiff_t Read(std::span<uint8_t> buffer) override { return m_inner->Read(buffer); }
        bool Write(std::span<const uint8_t> data) override
        {
            {
                std::lock_guard g(*m_lock);
                m_sink->insert(m_sink->end(), data.begin(), data.end());
            }
            return m_inner->Write(data);
        }
        bool Flush() override { return m_inner->Flush(); }
        void Close() override { m_inner->Close(); }

    private:
        std::unique_ptr<mwb::IByteStream> m_inner;
        std::shared_ptr<mwb::Bytes> m_sink;
        std::shared_ptr<std::mutex> m_lock;
    };

    // Encrypts one record exactly like AuthenticatedStream does.
    inline mwb::Bytes EncryptRecord(mwb::AesGcm& gcm, uint32_t seq, std::span<const uint8_t> plain)
    {
        mwb::Bytes rec(2 + plain.size() + 16);
        rec[0] = static_cast<uint8_t>(plain.size() >> 8);
        rec[1] = static_cast<uint8_t>(plain.size());
        const auto nonce = mwb::MakeNonce(seq);
        std::span<uint8_t> all(rec);
        Assert::IsTrue(gcm.Encrypt(nonce, all.first(2), plain, all.subspan(2, plain.size()), all.subspan(2 + plain.size(), 16)));
        return rec;
    }

    inline constexpr std::wstring_view TestKey = L"MwbEncryptionTestKey1234";
}
