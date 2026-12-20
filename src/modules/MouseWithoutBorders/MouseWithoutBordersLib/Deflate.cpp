#include "Deflate.h"

namespace mwb
{
    Bytes deflate_store(std::span<const uint8_t> data)
    {
        Bytes out;
        out.reserve(data.size() + (data.size() / 65535 + 1) * 5);
        size_t off = 0;
        do
        {
            const size_t n = std::min<size_t>(65535, data.size() - off);
            const bool final = (off + n) == data.size();
            out.push_back(final ? 0x01 : 0x00);
            const uint16_t len = static_cast<uint16_t>(n);
            const uint16_t nlen = static_cast<uint16_t>(~len);
            out.push_back(static_cast<uint8_t>(len & 0xFF));
            out.push_back(static_cast<uint8_t>(len >> 8));
            out.push_back(static_cast<uint8_t>(nlen & 0xFF));
            out.push_back(static_cast<uint8_t>(nlen >> 8));
            out.insert(out.end(), data.begin() + static_cast<ptrdiff_t>(off), data.begin() + static_cast<ptrdiff_t>(off + n));
            off += n;
        } while (off < data.size());
        return out;
    }

    namespace
    {
        constexpr int MaxBits = 15;
        constexpr int MaxLCodes = 286;
        constexpr int MaxDCodes = 30;
        constexpr int FixLCodes = 288;

        struct Huffman
        {
            std::array<int16_t, MaxBits + 1> count{};
            std::array<int16_t, FixLCodes> symbol{};
        };

        class Inflater
        {
        public:
            Inflater(std::span<const uint8_t> in, size_t maxOut) :
                m_in(in), m_max(maxOut)
            {
            }

            bool Run(Bytes& out)
            {
                int last = 0;
                do
                {
                    int bfinal = 0;
                    int type = 0;
                    if (!Bits(1, bfinal) || !Bits(2, type))
                        return false;
                    last = bfinal;
                    bool ok = false;
                    switch (type)
                    {
                    case 0:
                        ok = Stored(out);
                        break;
                    case 1:
                        ok = Fixed(out);
                        break;
                    case 2:
                        ok = Dynamic(out);
                        break;
                    default:
                        ok = false;
                        break;
                    }
                    if (!ok)
                        return false;
                } while (!last);
                return true;
            }

        private:
            bool Bits(int need, int& value)
            {
                uint32_t val = m_bitBuf;
                while (m_bitCnt < need)
                {
                    if (m_pos >= m_in.size())
                        return false;
                    val |= static_cast<uint32_t>(m_in[m_pos++]) << m_bitCnt;
                    m_bitCnt += 8;
                }
                m_bitBuf = val >> need;
                m_bitCnt -= need;
                value = static_cast<int>(val & ((1u << need) - 1));
                return true;
            }

            bool Stored(Bytes& out)
            {
                m_bitBuf = 0;
                m_bitCnt = 0;
                if (m_pos + 4 > m_in.size())
                    return false;
                const size_t len = m_in[m_pos] | (static_cast<size_t>(m_in[m_pos + 1]) << 8);
                const size_t nlen = m_in[m_pos + 2] | (static_cast<size_t>(m_in[m_pos + 3]) << 8);
                m_pos += 4;
                if (len != (~nlen & 0xFFFF))
                    return false;
                if (m_pos + len > m_in.size())
                    return false;
                if (out.size() + len > m_max)
                    return false;
                out.insert(out.end(), m_in.begin() + static_cast<ptrdiff_t>(m_pos), m_in.begin() + static_cast<ptrdiff_t>(m_pos + len));
                m_pos += len;
                return true;
            }

            bool Decode(const Huffman& h, int& sym)
            {
                int code = 0, first = 0, index = 0;
                for (int len = 1; len <= MaxBits; ++len)
                {
                    int bit = 0;
                    if (!Bits(1, bit))
                        return false;
                    code |= bit;
                    const int count = h.count[static_cast<size_t>(len)];
                    if (code - count < first)
                    {
                        const int idx = index + (code - first);
                        if (idx < 0 || idx >= static_cast<int>(h.symbol.size()))
                            return false;
                        sym = h.symbol[static_cast<size_t>(idx)];
                        return true;
                    }
                    index += count;
                    first += count;
                    first <<= 1;
                    code <<= 1;
                }
                return false;
            }

            // Returns 0 for complete, >0 for incomplete, <0 for over-subscribed.
            static int Construct(Huffman& h, const int16_t* length, int n)
            {
                h.count.fill(0);
                for (int s = 0; s < n; ++s)
                    h.count[static_cast<size_t>(length[s])]++;
                if (h.count[0] == n)
                    return 0;
                int left = 1;
                for (int len = 1; len <= MaxBits; ++len)
                {
                    left <<= 1;
                    left -= h.count[static_cast<size_t>(len)];
                    if (left < 0)
                        return left;
                }
                std::array<int16_t, MaxBits + 1> offs{};
                offs[1] = 0;
                for (int len = 1; len < MaxBits; ++len)
                    offs[static_cast<size_t>(len) + 1] = static_cast<int16_t>(offs[static_cast<size_t>(len)] + h.count[static_cast<size_t>(len)]);
                for (int s = 0; s < n; ++s)
                {
                    if (length[s] != 0)
                        h.symbol[static_cast<size_t>(offs[static_cast<size_t>(length[s])]++)] = static_cast<int16_t>(s);
                }
                return left;
            }

            bool Codes(Bytes& out, const Huffman& lencode, const Huffman& distcode)
            {
                static constexpr int16_t lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
                static constexpr int16_t lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
                static constexpr int16_t dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
                static constexpr int16_t dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
                for (;;)
                {
                    int symbol = 0;
                    if (!Decode(lencode, symbol))
                        return false;
                    if (symbol < 256)
                    {
                        if (out.size() + 1 > m_max)
                            return false;
                        out.push_back(static_cast<uint8_t>(symbol));
                    }
                    else if (symbol == 256)
                    {
                        return true;
                    }
                    else
                    {
                        symbol -= 257;
                        if (symbol >= 29)
                            return false;
                        int extra = 0;
                        if (!Bits(lext[symbol], extra))
                            return false;
                        const size_t len = static_cast<size_t>(lbase[symbol]) + static_cast<size_t>(extra);
                        int dsym = 0;
                        if (!Decode(distcode, dsym) || dsym < 0 || dsym >= 30)
                            return false;
                        if (!Bits(dext[dsym], extra))
                            return false;
                        const size_t dist = static_cast<size_t>(dbase[dsym]) + static_cast<size_t>(extra);
                        if (dist > out.size())
                            return false;
                        if (out.size() + len > m_max)
                            return false;
                        const size_t start = out.size() - dist;
                        for (size_t i = 0; i < len; ++i)
                            out.push_back(out[start + i]);
                    }
                }
            }

            bool Fixed(Bytes& out)
            {
                static const auto tables = [] {
                    std::pair<Huffman, Huffman> t;
                    int16_t lengths[FixLCodes]{};
                    int s = 0;
                    for (; s < 144; ++s)
                        lengths[s] = 8;
                    for (; s < 256; ++s)
                        lengths[s] = 9;
                    for (; s < 280; ++s)
                        lengths[s] = 7;
                    for (; s < FixLCodes; ++s)
                        lengths[s] = 8;
                    Construct(t.first, lengths, FixLCodes);
                    for (s = 0; s < MaxDCodes; ++s)
                        lengths[s] = 5;
                    Construct(t.second, lengths, MaxDCodes);
                    return t;
                }();
                return Codes(out, tables.first, tables.second);
            }

            bool Dynamic(Bytes& out)
            {
                static constexpr int16_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
                int nlen = 0, ndist = 0, ncode = 0;
                if (!Bits(5, nlen) || !Bits(5, ndist) || !Bits(4, ncode))
                    return false;
                nlen += 257;
                ndist += 1;
                ncode += 4;
                if (nlen > MaxLCodes || ndist > MaxDCodes)
                    return false;
                int16_t lengths[MaxLCodes + MaxDCodes]{};
                int index = 0;
                for (; index < ncode; ++index)
                {
                    int v = 0;
                    if (!Bits(3, v))
                        return false;
                    lengths[order[index]] = static_cast<int16_t>(v);
                }
                for (; index < 19; ++index)
                    lengths[order[index]] = 0;
                Huffman lencode, distcode;
                if (Construct(lencode, lengths, 19) != 0)
                    return false;

                index = 0;
                while (index < nlen + ndist)
                {
                    int symbol = 0;
                    if (!Decode(lencode, symbol))
                        return false;
                    if (symbol < 16)
                    {
                        lengths[index++] = static_cast<int16_t>(symbol);
                    }
                    else
                    {
                        int16_t len = 0;
                        int rep = 0;
                        if (symbol == 16)
                        {
                            if (index == 0)
                                return false;
                            len = lengths[index - 1];
                            if (!Bits(2, rep))
                                return false;
                            rep += 3;
                        }
                        else if (symbol == 17)
                        {
                            if (!Bits(3, rep))
                                return false;
                            rep += 3;
                        }
                        else
                        {
                            if (!Bits(7, rep))
                                return false;
                            rep += 11;
                        }
                        if (index + rep > nlen + ndist)
                            return false;
                        while (rep--)
                            lengths[index++] = len;
                    }
                }
                if (lengths[256] == 0)
                    return false;
                int err = Construct(lencode, lengths, nlen);
                if (err < 0 || (err > 0 && nlen - lencode.count[0] != 1))
                    return false;
                err = Construct(distcode, lengths + nlen, ndist);
                if (err < 0 || (err > 0 && ndist - distcode.count[0] != 1))
                    return false;
                return Codes(out, lencode, distcode);
            }

            std::span<const uint8_t> m_in;
            size_t m_max;
            size_t m_pos = 0;
            uint32_t m_bitBuf = 0;
            int m_bitCnt = 0;
        };
    }

    std::optional<Bytes> inflate(std::span<const uint8_t> data, size_t maxOutput)
    {
        Bytes out;
        Inflater inf(data, maxOutput);
        if (!inf.Run(out))
            return std::nullopt;
        return out;
    }

    // ---- Text formats -----------------------------------------------------------------------
    std::wstring BuildTextFormatString(const TextClipboard& clip)
    {
        std::wstring s;
        if (clip.unicodeText)
        {
            s += L"TXT";
            s += *clip.unicodeText;
            s += TextFormatSeparator;
        }
        if (clip.rtf)
        {
            s += L"RTF";
            s += *clip.rtf;
            s += TextFormatSeparator;
        }
        if (clip.html)
        {
            s += L"HTM";
            s += *clip.html;
            s += TextFormatSeparator;
        }
        return s;
    }

    TextClipboard ParseTextFormatString(std::wstring_view s)
    {
        std::vector<std::wstring_view> parts;
        size_t pos = 0;
        while (pos <= s.size())
        {
            size_t next = s.find(TextFormatSeparator, pos);
            if (next == std::wstring_view::npos)
                next = s.size();
            if (next > pos)
                parts.push_back(s.substr(pos, next - pos));
            pos = next + TextFormatSeparator.size();
        }

        TextClipboard clip;
        for (size_t i = 0; i < parts.size(); ++i)
        {
            std::wstring_view part = parts[i];
            while (!part.empty() && part.back() == L'\0')
                part.remove_suffix(1);
            while (!part.empty() && part.front() == L'\0')
                part.remove_prefix(1);
            if (part.empty())
                continue;
            if (StartsWithIgnoreCaseAscii(part, L"RTF"))
                clip.rtf = std::wstring(part.substr(3));
            else if (StartsWithIgnoreCaseAscii(part, L"HTM"))
                clip.html = std::wstring(part.substr(3));
            else if (StartsWithIgnoreCaseAscii(part, L"TXT"))
                clip.unicodeText = std::wstring(part.substr(3));
            else if (i == 0)
                clip.unicodeText = std::wstring(part);
        }
        return clip;
    }

    Bytes EncodeTextClipboard(const TextClipboard& clip)
    {
        const Bytes utf16 = WideToUtf16Le(BuildTextFormatString(clip));
        return deflate_store(utf16);
    }

    std::optional<TextClipboard> DecodeTextClipboard(std::span<const uint8_t> blob, size_t maxOutput)
    {
        auto raw = inflate(blob, maxOutput);
        if (!raw)
            return std::nullopt;
        return ParseTextFormatString(Utf16LeToWide(*raw));
    }
}
