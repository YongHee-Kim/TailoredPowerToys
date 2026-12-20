#include "MarkdownParser.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cwctype>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    constexpr int kMaxInlineDepth = 16;

    constexpr bool IsAsciiPunctuation(wchar_t ch) noexcept
    {
        return (ch >= L'!' && ch <= L'/') ||
               (ch >= L':' && ch <= L'@') ||
               (ch >= L'[' && ch <= L'`') ||
               (ch >= L'{' && ch <= L'~');
    }

    bool IsWordChar(wchar_t ch) noexcept
    {
        return std::iswalnum(static_cast<wint_t>(ch)) != 0;
    }

    constexpr bool IsHorizontalSpace(wchar_t ch) noexcept
    {
        return ch == L' ' || ch == L'\t';
    }

    void AppendCodePointUtf16(std::wstring& out, uint32_t cp)
    {
        if (cp <= 0xFFFFu)
        {
            out.push_back(static_cast<wchar_t>(cp));
        }
        else if (cp <= 0x10FFFFu)
        {
            const uint32_t adjusted = cp - 0x10000u;
            out.push_back(static_cast<wchar_t>(0xD800u + (adjusted >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00u + (adjusted & 0x3FFu)));
        }
        else
        {
            out.push_back(static_cast<wchar_t>(0xFFFDu));
        }
    }

    std::wstring_view TrimHorizontalSpace(std::wstring_view text) noexcept
    {
        while (!text.empty() && IsHorizontalSpace(text.front()))
        {
            text.remove_prefix(1);
        }
        while (!text.empty() && IsHorizontalSpace(text.back()))
        {
            text.remove_suffix(1);
        }
        return text;
    }

    std::wstring_view TrimRightHorizontalSpace(std::wstring_view text) noexcept
    {
        while (!text.empty() && IsHorizontalSpace(text.back()))
        {
            text.remove_suffix(1);
        }
        return text;
    }

    std::wstring NormalizeText(std::wstring_view input)
    {
        if (!input.empty() && input.front() == L'\uFEFF')
        {
            input.remove_prefix(1);
        }

        std::wstring out;
        out.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i)
        {
            const wchar_t ch = input[i];
            if (ch == L'\r')
            {
                if (i + 1 < input.size() && input[i + 1] == L'\n')
                {
                    ++i;
                }
                out.push_back(L'\n');
            }
            else
            {
                out.push_back(ch);
            }
        }
        return out;
    }

    std::vector<std::wstring_view> SplitLines(std::wstring_view normalized)
    {
        std::vector<std::wstring_view> lines;
        if (normalized.empty())
        {
            return lines;
        }
        size_t start = 0;
        while (start <= normalized.size())
        {
            const size_t nl = normalized.find(L'\n', start);
            if (nl == std::wstring_view::npos)
            {
                lines.push_back(normalized.substr(start));
                break;
            }
            lines.push_back(normalized.substr(start, nl - start));
            start = nl + 1;
            if (start == normalized.size())
            {
                break;
            }
        }
        return lines;
    }

    size_t CountLeadingIndent(std::wstring_view line, size_t& outCharPos) noexcept
    {
        size_t cols = 0;
        size_t pos = 0;
        while (pos < line.size())
        {
            if (line[pos] == L' ')
            {
                ++cols;
                ++pos;
            }
            else if (line[pos] == L'\t')
            {
                cols += 4u - (cols % 4u);
                ++pos;
            }
            else
            {
                break;
            }
        }
        outCharPos = pos;
        return cols;
    }

    std::wstring StripLeadingIndentColumns(std::wstring_view line, size_t maxCols)
    {
        size_t cols = 0;
        size_t pos = 0;
        std::wstring remainder;
        while (pos < line.size() && cols < maxCols)
        {
            if (line[pos] == L' ')
            {
                ++cols;
                ++pos;
            }
            else if (line[pos] == L'\t')
            {
                const size_t tabWidth = 4u - (cols % 4u);
                if (cols + tabWidth > maxCols)
                {
                    const size_t leftoverSpaces = (cols + tabWidth) - maxCols;
                    remainder.append(leftoverSpaces, L' ');
                    cols = maxCols;
                    ++pos;
                }
                else
                {
                    cols += tabWidth;
                    ++pos;
                }
            }
            else
            {
                break;
            }
        }
        remainder.append(line.substr(pos));
        return remainder;
    }

    bool IsBlankLine(std::wstring_view line) noexcept
    {
        for (const wchar_t ch : line)
        {
            if (!IsHorizontalSpace(ch))
            {
                return false;
            }
        }
        return true;
    }

    bool IsHorizontalRule(std::wstring_view line) noexcept
    {
        size_t pos = 0;
        const size_t indent = CountLeadingIndent(line, pos);
        if (indent > 3 || pos >= line.size())
        {
            return false;
        }
        const wchar_t marker = line[pos];
        if (marker != L'-' && marker != L'*' && marker != L'_')
        {
            return false;
        }
        size_t count = 0;
        for (size_t i = pos; i < line.size(); ++i)
        {
            const wchar_t ch = line[i];
            if (ch == marker)
            {
                ++count;
            }
            else if (!IsHorizontalSpace(ch))
            {
                return false;
            }
        }
        return count >= 3;
    }

    bool TryParseFenceOpen(
        std::wstring_view line,
        wchar_t& outChar,
        size_t& outLen,
        size_t& outIndent,
        std::wstring& outLang)
    {
        size_t pos = 0;
        const size_t indent = CountLeadingIndent(line, pos);
        if (indent > 3 || pos >= line.size())
        {
            return false;
        }
        const wchar_t ch = line[pos];
        if (ch != L'`' && ch != L'~')
        {
            return false;
        }
        size_t len = 0;
        while (pos + len < line.size() && line[pos + len] == ch)
        {
            ++len;
        }
        if (len < 3)
        {
            return false;
        }
        const std::wstring_view info = TrimHorizontalSpace(line.substr(pos + len));
        if (ch == L'`' && info.find(L'`') != std::wstring_view::npos)
        {
            return false;
        }
        // Take first token as language label if multiple tokens exist.
        size_t langEnd = 0;
        while (langEnd < info.size() && !IsHorizontalSpace(info[langEnd]))
        {
            ++langEnd;
        }
        outChar = ch;
        outLen = len;
        outIndent = indent;
        outLang.assign(info.substr(0, langEnd));
        return true;
    }

    bool IsFenceClose(std::wstring_view line, wchar_t fenceChar, size_t minLen) noexcept
    {
        size_t pos = 0;
        const size_t indent = CountLeadingIndent(line, pos);
        if (indent > 3 || pos >= line.size() || line[pos] != fenceChar)
        {
            return false;
        }
        size_t len = 0;
        while (pos + len < line.size() && line[pos + len] == fenceChar)
        {
            ++len;
        }
        if (len < minLen)
        {
            return false;
        }
        return IsBlankLine(line.substr(pos + len));
    }

    bool TryParseAtxHeading(std::wstring_view line, int& outLevel, std::wstring_view& outContent) noexcept
    {
        size_t pos = 0;
        const size_t indent = CountLeadingIndent(line, pos);
        if (indent > 3 || pos >= line.size() || line[pos] != L'#')
        {
            return false;
        }
        int level = 0;
        while (pos < line.size() && line[pos] == L'#')
        {
            ++level;
            ++pos;
        }
        if (level < 1 || level > 6)
        {
            return false;
        }
        if (pos < line.size() && !IsHorizontalSpace(line[pos]))
        {
            return false;
        }
        std::wstring_view content = TrimHorizontalSpace(line.substr(pos));
        // Strip optional closing ### sequence if preceded by whitespace (or entire line is ###).
        if (!content.empty())
        {
            size_t end = content.size();
            while (end > 0 && content[end - 1] == L'#')
            {
                --end;
            }
            if (end == 0)
            {
                content = {};
            }
            else if (end < content.size() && IsHorizontalSpace(content[end - 1]))
            {
                content = TrimRightHorizontalSpace(content.substr(0, end));
            }
        }
        outLevel = level;
        outContent = content;
        return true;
    }

    bool TryParseSetextUnderline(std::wstring_view line, int& outLevel) noexcept
    {
        size_t pos = 0;
        const size_t indent = CountLeadingIndent(line, pos);
        if (indent > 3 || pos >= line.size())
        {
            return false;
        }
        const wchar_t marker = line[pos];
        if (marker != L'=' && marker != L'-')
        {
            return false;
        }
        size_t scan = pos;
        while (scan < line.size() && line[scan] == marker)
        {
            ++scan;
        }
        if (scan == pos || !IsBlankLine(line.substr(scan)))
        {
            return false;
        }
        outLevel = (marker == L'=') ? 1 : 2;
        return true;
    }

    bool TryParseBlockquoteLine(std::wstring_view line, int& outDepth, std::wstring_view& outContent) noexcept
    {
        int depth = 0;
        std::wstring_view current = line;
        while (!current.empty())
        {
            size_t pos = 0;
            const size_t indent = CountLeadingIndent(current, pos);
            if (indent > 3 || pos >= current.size() || current[pos] != L'>')
            {
                break;
            }
            ++depth;
            ++pos;
            if (pos < current.size() && current[pos] == L' ')
            {
                ++pos;
            }
            current = current.substr(pos);
        }
        if (depth == 0)
        {
            return false;
        }
        outDepth = depth;
        outContent = current;
        return true;
    }

    bool TryParseListItem(
        std::wstring_view line,
        MarkdownListKind& outKind,
        int& outDepth,
        int& outOrderedIndex,
        bool& outTaskChecked,
        std::wstring_view& outContent) noexcept
    {
        size_t pos = 0;
        const size_t indent = CountLeadingIndent(line, pos);
        if (pos >= line.size())
        {
            return false;
        }

        const wchar_t ch = line[pos];
        if (ch == L'-' || ch == L'*' || ch == L'+')
        {
            if (pos + 1 < line.size() && !IsHorizontalSpace(line[pos + 1]))
            {
                return false;
            }
            std::wstring_view rest = (pos + 1 < line.size()) ? line.substr(pos + 2) : std::wstring_view{};
            while (!rest.empty() && IsHorizontalSpace(rest.front()))
            {
                rest.remove_prefix(1);
            }

            // Check GFM task checkbox: [ ] / [x] / [X]
            if (rest.size() >= 3 && rest[0] == L'[' && rest[2] == L']' &&
                (rest[1] == L' ' || rest[1] == L'x' || rest[1] == L'X') &&
                (rest.size() == 3 || IsHorizontalSpace(rest[3])))
            {
                outKind = MarkdownListKind::Task;
                outDepth = static_cast<int>(indent / 2u);
                outOrderedIndex = 0;
                outTaskChecked = (rest[1] == L'x' || rest[1] == L'X');
                outContent = (rest.size() > 3) ? TrimHorizontalSpace(rest.substr(4)) : std::wstring_view{};
                return true;
            }

            outKind = MarkdownListKind::Unordered;
            outDepth = static_cast<int>(indent / 2u);
            outOrderedIndex = 0;
            outTaskChecked = false;
            outContent = TrimRightHorizontalSpace(rest);
            return true;
        }

        if (ch >= L'0' && ch <= L'9')
        {
            size_t digitEnd = pos;
            int value = 0;
            while (digitEnd < line.size() && line[digitEnd] >= L'0' && line[digitEnd] <= L'9' && (digitEnd - pos) < 9)
            {
                value = value * 10 + static_cast<int>(line[digitEnd] - L'0');
                ++digitEnd;
            }
            if (digitEnd < line.size() && (line[digitEnd] == L'.' || line[digitEnd] == L')'))
            {
                const size_t afterDelim = digitEnd + 1;
                if (afterDelim < line.size() && IsHorizontalSpace(line[afterDelim]))
                {
                    outKind = MarkdownListKind::Ordered;
                    outDepth = static_cast<int>(indent / 2u);
                    outOrderedIndex = value;
                    outTaskChecked = false;
                    outContent = TrimHorizontalSpace(line.substr(afterDelim + 1));
                    return true;
                }
            }
        }

        return false;
    }

    bool LineHasUnescapedPipe(std::wstring_view line) noexcept
    {
        for (size_t i = 0; i < line.size(); ++i)
        {
            if (line[i] == L'\\' && i + 1 < line.size())
            {
                ++i;
                continue;
            }
            if (line[i] == L'|')
            {
                return true;
            }
        }
        return false;
    }

    std::vector<std::wstring> SplitTableCells(std::wstring_view line)
    {
        std::wstring_view trimmed = TrimHorizontalSpace(line);
        if (!trimmed.empty() && trimmed.front() == L'|')
        {
            trimmed.remove_prefix(1);
        }
        if (!trimmed.empty() && trimmed.back() == L'|')
        {
            // Only strip trailing pipe if not escaped.
            size_t backslashes = 0;
            size_t scan = trimmed.size() - 1;
            while (scan > 0 && trimmed[scan - 1] == L'\\')
            {
                ++backslashes;
                --scan;
            }
            if ((backslashes % 2u) == 0)
            {
                trimmed.remove_suffix(1);
            }
        }

        std::vector<std::wstring> cells;
        std::wstring current;
        for (size_t i = 0; i < trimmed.size(); ++i)
        {
            const wchar_t ch = trimmed[i];
            if (ch == L'\\' && i + 1 < trimmed.size() && trimmed[i + 1] == L'|')
            {
                current.push_back(L'|');
                ++i;
            }
            else if (ch == L'|')
            {
                cells.emplace_back(TrimHorizontalSpace(current));
                current.clear();
            }
            else
            {
                current.push_back(ch);
            }
        }
        cells.emplace_back(TrimHorizontalSpace(current));
        return cells;
    }

    bool TryParseTableSeparator(std::wstring_view line, std::vector<MarkdownTableAlign>& outAligns)
    {
        outAligns.clear();
        if (!LineHasUnescapedPipe(line))
        {
            return false;
        }
        const auto cells = SplitTableCells(line);
        if (cells.empty())
        {
            return false;
        }
        outAligns.reserve(cells.size());
        for (const auto& cell : cells)
        {
            if (cell.empty())
            {
                return false;
            }
            size_t start = 0;
            size_t end = cell.size();
            const bool leftColon = cell[start] == L':';
            if (leftColon)
            {
                ++start;
            }
            const bool rightColon = end > start && cell[end - 1] == L':';
            if (rightColon)
            {
                --end;
            }
            if (end <= start)
            {
                return false;
            }
            for (size_t i = start; i < end; ++i)
            {
                if (cell[i] != L'-')
                {
                    return false;
                }
            }
            if (leftColon && rightColon)
            {
                outAligns.push_back(MarkdownTableAlign::Center);
            }
            else if (rightColon)
            {
                outAligns.push_back(MarkdownTableAlign::Right);
            }
            else
            {
                outAligns.push_back(MarkdownTableAlign::Left);
            }
        }
        return true;
    }

    void AppendSpan(
        std::vector<MarkdownInlineSpan>& out,
        std::wstring_view text,
        std::wstring_view url,
        uint8_t style)
    {
        if (text.empty() && !HasInlineStyle(style, MarkdownInlineStyle::Image))
        {
            return;
        }
        if (!out.empty() &&
            !HasInlineStyle(style, MarkdownInlineStyle::Image) &&
            !HasInlineStyle(out.back().style, MarkdownInlineStyle::Image) &&
            out.back().style == style &&
            out.back().url == url)
        {
            out.back().text.append(text);
            return;
        }
        MarkdownInlineSpan span;
        span.text.assign(text);
        span.url.assign(url);
        span.style = style;
        out.push_back(std::move(span));
    }

    size_t FindMatchingBacktickRun(std::wstring_view text, size_t startAfterOpen, size_t runLen) noexcept
    {
        size_t pos = startAfterOpen;
        while (pos < text.size())
        {
            if (text[pos] == L'`')
            {
                size_t len = 0;
                while (pos + len < text.size() && text[pos + len] == L'`')
                {
                    ++len;
                }
                if (len == runLen)
                {
                    return pos;
                }
                pos += len;
            }
            else
            {
                ++pos;
            }
        }
        return std::wstring_view::npos;
    }

    size_t FindClosingDelimiter(
        std::wstring_view text,
        size_t startPos,
        std::wstring_view delim,
        bool checkRightWordBoundary) noexcept
    {
        size_t pos = startPos;
        while (pos < text.size())
        {
            const wchar_t ch = text[pos];
            if (ch == L'\\' && pos + 1 < text.size())
            {
                pos += 2;
                continue;
            }
            if (ch == L'`')
            {
                size_t runLen = 0;
                while (pos + runLen < text.size() && text[pos + runLen] == L'`')
                {
                    ++runLen;
                }
                const size_t closeTick = FindMatchingBacktickRun(text, pos + runLen, runLen);
                if (closeTick != std::wstring_view::npos)
                {
                    pos = closeTick + runLen;
                    continue;
                }
                pos += runLen;
                continue;
            }

            if (text.substr(pos, delim.size()) == delim)
            {
                // Avoid matching an empty run like "****" or closing immediately after whitespace.
                if (pos > startPos && !IsHorizontalSpace(text[pos - 1]))
                {
                    if (checkRightWordBoundary)
                    {
                        const size_t after = pos + delim.size();
                        if (after >= text.size() || !IsWordChar(text[after]))
                        {
                            return pos;
                        }
                    }
                    else
                    {
                        return pos;
                    }
                }
            }
            ++pos;
        }
        return std::wstring_view::npos;
    }

    bool TryParseLinkOrImage(
        std::wstring_view text,
        size_t startPos,
        bool isImage,
        std::wstring_view& outLabel,
        std::wstring& outUrl,
        size_t& outNextPos)
    {
        const size_t openBracket = isImage ? startPos + 1 : startPos;
        if (openBracket >= text.size() || text[openBracket] != L'[')
        {
            return false;
        }
        if (isImage && text[startPos] != L'!')
        {
            return false;
        }

        int bracketDepth = 1;
        size_t pos = openBracket + 1;
        size_t closeBracket = std::wstring_view::npos;
        while (pos < text.size())
        {
            if (text[pos] == L'\\' && pos + 1 < text.size())
            {
                pos += 2;
                continue;
            }
            if (text[pos] == L'[')
            {
                ++bracketDepth;
            }
            else if (text[pos] == L']')
            {
                --bracketDepth;
                if (bracketDepth == 0)
                {
                    closeBracket = pos;
                    break;
                }
            }
            ++pos;
        }
        if (closeBracket == std::wstring_view::npos)
        {
            return false;
        }

        const size_t openParen = closeBracket + 1;
        if (openParen >= text.size() || text[openParen] != L'(')
        {
            return false;
        }

        int parenDepth = 1;
        size_t scan = openParen + 1;
        while (scan < text.size() && parenDepth > 0)
        {
            if (text[scan] == L'\\' && scan + 1 < text.size())
            {
                scan += 2;
                continue;
            }
            if (text[scan] == L'(')
            {
                ++parenDepth;
            }
            else if (text[scan] == L')')
            {
                --parenDepth;
                if (parenDepth == 0)
                {
                    break;
                }
            }
            ++scan;
        }
        if (parenDepth != 0 || scan >= text.size())
        {
            return false;
        }

        std::wstring_view rawDest = TrimHorizontalSpace(text.substr(openParen + 1, scan - openParen - 1));
        if (!rawDest.empty() && rawDest.front() == L'<')
        {
            const size_t gt = rawDest.find(L'>');
            if (gt != std::wstring_view::npos)
            {
                rawDest = rawDest.substr(1, gt - 1);
            }
        }
        else
        {
            // Strip optional quoted title after whitespace: url "title" or url 'title'.
            size_t ws = 0;
            while (ws < rawDest.size() && !IsHorizontalSpace(rawDest[ws]))
            {
                ++ws;
            }
            rawDest = rawDest.substr(0, ws);
        }

        outLabel = text.substr(openBracket + 1, closeBracket - openBracket - 1);
        outUrl.assign(rawDest);
        outNextPos = scan + 1;
        return true;
    }

    void ParseInlineRecursive(
        std::wstring_view text,
        uint8_t baseStyle,
        std::wstring_view baseUrl,
        int depth,
        std::vector<MarkdownInlineSpan>& out)
    {
        if (depth > kMaxInlineDepth)
        {
            AppendSpan(out, text, baseUrl, baseStyle);
            return;
        }

        size_t pos = 0;
        size_t plainStart = 0;
        auto flushPlain = [&](size_t endPos) {
            if (endPos > plainStart)
            {
                AppendSpan(out, text.substr(plainStart, endPos - plainStart), baseUrl, baseStyle);
            }
        };

        while (pos < text.size())
        {
            const wchar_t ch = text[pos];

            // Backslash escape for ASCII punctuation.
            if (ch == L'\\' && pos + 1 < text.size() && IsAsciiPunctuation(text[pos + 1]))
            {
                flushPlain(pos);
                AppendSpan(out, text.substr(pos + 1, 1), baseUrl, baseStyle);
                pos += 2;
                plainStart = pos;
                continue;
            }

            // Inline code span.
            if (ch == L'`')
            {
                size_t runLen = 0;
                while (pos + runLen < text.size() && text[pos + runLen] == L'`')
                {
                    ++runLen;
                }
                const size_t closeTick = FindMatchingBacktickRun(text, pos + runLen, runLen);
                if (closeTick != std::wstring_view::npos)
                {
                    flushPlain(pos);
                    std::wstring_view code = text.substr(pos + runLen, closeTick - (pos + runLen));
                    if (code.size() >= 2 && code.front() == L' ' && code.back() == L' ')
                    {
                        bool allSpaces = true;
                        for (const wchar_t c : code)
                        {
                            if (c != L' ')
                            {
                                allSpaces = false;
                                break;
                            }
                        }
                        if (!allSpaces)
                        {
                            code = code.substr(1, code.size() - 2);
                        }
                    }
                    AppendSpan(out, code, baseUrl, AddInlineStyle(baseStyle, MarkdownInlineStyle::Code));
                    pos = closeTick + runLen;
                    plainStart = pos;
                    continue;
                }
                pos += runLen;
                continue;
            }

            // Image ![alt](src).
            if (ch == L'!' && pos + 1 < text.size() && text[pos + 1] == L'[')
            {
                std::wstring_view alt;
                std::wstring src;
                size_t nextPos = 0;
                if (TryParseLinkOrImage(text, pos, true, alt, src, nextPos))
                {
                    flushPlain(pos);
                    AppendSpan(out, alt, src, AddInlineStyle(baseStyle, MarkdownInlineStyle::Image));
                    pos = nextPos;
                    plainStart = pos;
                    continue;
                }
            }

            // Link [label](url).
            if (ch == L'[' && !HasInlineStyle(baseStyle, MarkdownInlineStyle::Link))
            {
                std::wstring_view label;
                std::wstring url;
                size_t nextPos = 0;
                if (TryParseLinkOrImage(text, pos, false, label, url, nextPos))
                {
                    flushPlain(pos);
                    ParseInlineRecursive(label, AddInlineStyle(baseStyle, MarkdownInlineStyle::Link), url, depth + 1, out);
                    pos = nextPos;
                    plainStart = pos;
                    continue;
                }
            }

            // Strikethrough ~~text~~.
            if (ch == L'~' && pos + 1 < text.size() && text[pos + 1] == L'~')
            {
                if (pos + 2 < text.size() && !IsHorizontalSpace(text[pos + 2]))
                {
                    const size_t closePos = FindClosingDelimiter(text, pos + 2, L"~~", false);
                    if (closePos != std::wstring_view::npos)
                    {
                        flushPlain(pos);
                        ParseInlineRecursive(
                            text.substr(pos + 2, closePos - (pos + 2)),
                            AddInlineStyle(baseStyle, MarkdownInlineStyle::Strikethrough),
                            baseUrl,
                            depth + 1,
                            out);
                        pos = closePos + 2;
                        plainStart = pos;
                        continue;
                    }
                }
            }

            // Emphasis & Strong (* / _).
            if (ch == L'*' || ch == L'_')
            {
                const bool isUnderscore = (ch == L'_');
                const bool leftOk = !isUnderscore || pos == 0 || !IsWordChar(text[pos - 1]);
                if (leftOk)
                {
                    const wchar_t triple[3]{ ch, ch, ch };
                    const wchar_t dbl[2]{ ch, ch };
                    const wchar_t sgl[1]{ ch };
                    const std::wstring_view tripleView(triple, 3);
                    const std::wstring_view dblView(dbl, 2);
                    const std::wstring_view sglView(sgl, 1);

                    // Try *** / ___ first.
                    if (text.substr(pos, 3) == tripleView && pos + 3 < text.size() && !IsHorizontalSpace(text[pos + 3]))
                    {
                        const size_t closePos = FindClosingDelimiter(text, pos + 3, tripleView, isUnderscore);
                        if (closePos != std::wstring_view::npos)
                        {
                            flushPlain(pos);
                            const uint8_t style = AddInlineStyle(AddInlineStyle(baseStyle, MarkdownInlineStyle::Bold), MarkdownInlineStyle::Italic);
                            ParseInlineRecursive(text.substr(pos + 3, closePos - (pos + 3)), style, baseUrl, depth + 1, out);
                            pos = closePos + 3;
                            plainStart = pos;
                            continue;
                        }
                    }

                    // Try ** / __.
                    if (text.substr(pos, 2) == dblView && pos + 2 < text.size() && !IsHorizontalSpace(text[pos + 2]))
                    {
                        const size_t closePos = FindClosingDelimiter(text, pos + 2, dblView, isUnderscore);
                        if (closePos != std::wstring_view::npos)
                        {
                            flushPlain(pos);
                            ParseInlineRecursive(
                                text.substr(pos + 2, closePos - (pos + 2)),
                                AddInlineStyle(baseStyle, MarkdownInlineStyle::Bold),
                                baseUrl,
                                depth + 1,
                                out);
                            pos = closePos + 2;
                            plainStart = pos;
                            continue;
                        }
                    }

                    // Try * / _.
                    if (pos + 1 < text.size() && text[pos + 1] != ch && !IsHorizontalSpace(text[pos + 1]))
                    {
                        const size_t closePos = FindClosingDelimiter(text, pos + 1, sglView, isUnderscore);
                        if (closePos != std::wstring_view::npos)
                        {
                            flushPlain(pos);
                            ParseInlineRecursive(
                                text.substr(pos + 1, closePos - (pos + 1)),
                                AddInlineStyle(baseStyle, MarkdownInlineStyle::Italic),
                                baseUrl,
                                depth + 1,
                                out);
                            pos = closePos + 1;
                            plainStart = pos;
                            continue;
                        }
                    }
                }
            }

            ++pos;
        }

        flushPlain(text.size());
    }

    std::vector<MarkdownInlineSpan> ParseInlineSpans(std::wstring_view text)
    {
        std::vector<MarkdownInlineSpan> spans;
        if (!text.empty())
        {
            ParseInlineRecursive(text, 0, {}, 0, spans);
        }
        return spans;
    }

    bool StartsBlockConstruct(std::wstring_view line) noexcept
    {
        wchar_t fenceChar = L'\0';
        size_t fenceLen = 0;
        size_t fenceIndent = 0;
        std::wstring fenceLang;
        if (TryParseFenceOpen(line, fenceChar, fenceLen, fenceIndent, fenceLang))
        {
            return true;
        }
        int headingLevel = 0;
        std::wstring_view headingText;
        if (TryParseAtxHeading(line, headingLevel, headingText))
        {
            return true;
        }
        if (IsHorizontalRule(line))
        {
            return true;
        }
        int bqDepth = 0;
        std::wstring_view bqText;
        if (TryParseBlockquoteLine(line, bqDepth, bqText))
        {
            return true;
        }
        MarkdownListKind listKind = MarkdownListKind::None;
        int listDepth = 0;
        int orderedIndex = 0;
        bool taskChecked = false;
        std::wstring_view listContent;
        if (TryParseListItem(line, listKind, listDepth, orderedIndex, taskChecked, listContent))
        {
            return true;
        }
        return false;
    }
}

std::wstring DecodeUtf8ToWide(std::string_view utf8Input)
{
    if (utf8Input.size() >= 3 &&
        static_cast<unsigned char>(utf8Input[0]) == 0xEF &&
        static_cast<unsigned char>(utf8Input[1]) == 0xBB &&
        static_cast<unsigned char>(utf8Input[2]) == 0xBF)
    {
        utf8Input.remove_prefix(3);
    }

    std::wstring out;
    out.reserve(utf8Input.size());

    size_t i = 0;
    while (i < utf8Input.size())
    {
        const uint8_t b0 = static_cast<uint8_t>(utf8Input[i]);
        if (b0 < 0x80u)
        {
            out.push_back(static_cast<wchar_t>(b0));
            ++i;
        }
        else if ((b0 & 0xE0u) == 0xC0u)
        {
            if (i + 1 < utf8Input.size())
            {
                const uint8_t b1 = static_cast<uint8_t>(utf8Input[i + 1]);
                if ((b1 & 0xC0u) == 0x80u)
                {
                    const uint32_t cp = (static_cast<uint32_t>(b0 & 0x1Fu) << 6) | static_cast<uint32_t>(b1 & 0x3Fu);
                    if (cp >= 0x80u)
                    {
                        AppendCodePointUtf16(out, cp);
                        i += 2;
                        continue;
                    }
                }
            }
            out.push_back(static_cast<wchar_t>(0xFFFDu));
            ++i;
        }
        else if ((b0 & 0xF0u) == 0xE0u)
        {
            if (i + 2 < utf8Input.size())
            {
                const uint8_t b1 = static_cast<uint8_t>(utf8Input[i + 1]);
                const uint8_t b2 = static_cast<uint8_t>(utf8Input[i + 2]);
                if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u)
                {
                    const uint32_t cp = (static_cast<uint32_t>(b0 & 0x0Fu) << 12) |
                                        (static_cast<uint32_t>(b1 & 0x3Fu) << 6) |
                                        static_cast<uint32_t>(b2 & 0x3Fu);
                    if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu))
                    {
                        AppendCodePointUtf16(out, cp);
                        i += 3;
                        continue;
                    }
                }
            }
            out.push_back(static_cast<wchar_t>(0xFFFDu));
            ++i;
        }
        else if ((b0 & 0xF8u) == 0xF0u)
        {
            if (i + 3 < utf8Input.size())
            {
                const uint8_t b1 = static_cast<uint8_t>(utf8Input[i + 1]);
                const uint8_t b2 = static_cast<uint8_t>(utf8Input[i + 2]);
                const uint8_t b3 = static_cast<uint8_t>(utf8Input[i + 3]);
                if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u)
                {
                    const uint32_t cp = (static_cast<uint32_t>(b0 & 0x07u) << 18) |
                                        (static_cast<uint32_t>(b1 & 0x3Fu) << 12) |
                                        (static_cast<uint32_t>(b2 & 0x3Fu) << 6) |
                                        static_cast<uint32_t>(b3 & 0x3Fu);
                    if (cp >= 0x10000u && cp <= 0x10FFFFu)
                    {
                        AppendCodePointUtf16(out, cp);
                        i += 4;
                        continue;
                    }
                }
            }
            out.push_back(static_cast<wchar_t>(0xFFFDu));
            ++i;
        }
        else
        {
            out.push_back(static_cast<wchar_t>(0xFFFDu));
            ++i;
        }
    }

    return out;
}

MarkdownDocument ParseMarkdownUtf8(std::string_view utf8Input)
{
    return ParseMarkdown(DecodeUtf8ToWide(utf8Input));
}

MarkdownDocument ParseMarkdown(std::wstring_view input)
{
    MarkdownDocument doc;
    const std::wstring normalized = NormalizeText(input);
    const std::vector<std::wstring_view> lines = SplitLines(normalized);

    size_t i = 0;
    while (i < lines.size())
    {
        const std::wstring_view line = lines[i];
        if (IsBlankLine(line))
        {
            ++i;
            continue;
        }

        // 1. Fenced code block.
        wchar_t fenceChar = L'\0';
        size_t fenceLen = 0;
        size_t fenceIndent = 0;
        std::wstring fenceLang;
        if (TryParseFenceOpen(line, fenceChar, fenceLen, fenceIndent, fenceLang))
        {
            MarkdownBlock block;
            block.type = MarkdownBlockType::CodeBlock;
            block.codeLanguage = std::move(fenceLang);
            ++i;
            std::wstring code;
            bool firstLine = true;
            while (i < lines.size() && !IsFenceClose(lines[i], fenceChar, fenceLen))
            {
                if (!firstLine)
                {
                    code.push_back(L'\n');
                }
                firstLine = false;
                code.append(StripLeadingIndentColumns(lines[i], fenceIndent));
                ++i;
            }
            if (i < lines.size())
            {
                ++i; // consume closing fence
            }
            block.codeText = std::move(code);
            doc.blocks.push_back(std::move(block));
            continue;
        }

        // 2. ATX heading.
        int headingLevel = 0;
        std::wstring_view headingText;
        if (TryParseAtxHeading(line, headingLevel, headingText))
        {
            MarkdownBlock block;
            block.type = MarkdownBlockType::Heading;
            block.headingLevel = headingLevel;
            block.spans = ParseInlineSpans(headingText);
            doc.blocks.push_back(std::move(block));
            ++i;
            continue;
        }

        // 3. Horizontal rule.
        if (IsHorizontalRule(line))
        {
            MarkdownBlock block;
            block.type = MarkdownBlockType::HorizontalRule;
            doc.blocks.push_back(std::move(block));
            ++i;
            continue;
        }

        // 4. Indented code block (4+ columns).
        size_t firstNonBlank = 0;
        if (CountLeadingIndent(line, firstNonBlank) >= 4)
        {
            MarkdownBlock block;
            block.type = MarkdownBlockType::CodeBlock;
            std::vector<std::wstring> codeLines;
            while (i < lines.size())
            {
                if (IsBlankLine(lines[i]))
                {
                    codeLines.emplace_back();
                    ++i;
                }
                else
                {
                    size_t tmpPos = 0;
                    if (CountLeadingIndent(lines[i], tmpPos) >= 4)
                    {
                        codeLines.push_back(StripLeadingIndentColumns(lines[i], 4));
                        ++i;
                    }
                    else
                    {
                        break;
                    }
                }
            }
            while (!codeLines.empty() && codeLines.back().empty())
            {
                codeLines.pop_back();
            }
            for (size_t idx = 0; idx < codeLines.size(); ++idx)
            {
                if (idx > 0)
                {
                    block.codeText.push_back(L'\n');
                }
                block.codeText.append(codeLines[idx]);
            }
            doc.blocks.push_back(std::move(block));
            continue;
        }

        // 5. Blockquote.
        int bqDepth = 0;
        std::wstring_view bqContent;
        if (TryParseBlockquoteLine(line, bqDepth, bqContent))
        {
            MarkdownBlock block;
            block.type = MarkdownBlockType::Blockquote;
            block.blockquoteDepth = bqDepth;
            std::wstring text(TrimHorizontalSpace(bqContent));
            ++i;
            while (i < lines.size())
            {
                int nextDepth = 0;
                std::wstring_view nextContent;
                if (TryParseBlockquoteLine(lines[i], nextDepth, nextContent) && nextDepth == bqDepth)
                {
                    const std::wstring_view trimmedNext = TrimHorizontalSpace(nextContent);
                    if (trimmedNext.empty())
                    {
                        ++i;
                        break;
                    }
                    if (!text.empty())
                    {
                        text.push_back(L' ');
                    }
                    text.append(trimmedNext);
                    ++i;
                }
                else
                {
                    break;
                }
            }
            block.spans = ParseInlineSpans(text);
            doc.blocks.push_back(std::move(block));
            continue;
        }

        // 6. List item (unordered / ordered / GFM task).
        MarkdownListKind listKind = MarkdownListKind::None;
        int listDepth = 0;
        int orderedIndex = 0;
        bool taskChecked = false;
        std::wstring_view listContent;
        if (TryParseListItem(line, listKind, listDepth, orderedIndex, taskChecked, listContent))
        {
            MarkdownBlock block;
            block.type = MarkdownBlockType::ListItem;
            block.listKind = listKind;
            block.listDepth = listDepth;
            block.orderedIndex = orderedIndex;
            block.taskChecked = taskChecked;
            std::wstring text(TrimHorizontalSpace(listContent));
            ++i;
            // Collect indented continuation lines belonging to this list item.
            while (i < lines.size() && !IsBlankLine(lines[i]))
            {
                size_t contPos = 0;
                if (CountLeadingIndent(lines[i], contPos) > static_cast<size_t>(listDepth) * 2u &&
                    !StartsBlockConstruct(lines[i]))
                {
                    if (!text.empty())
                    {
                        text.push_back(L' ');
                    }
                    text.append(TrimHorizontalSpace(lines[i]));
                    ++i;
                }
                else
                {
                    break;
                }
            }
            block.spans = ParseInlineSpans(text);
            doc.blocks.push_back(std::move(block));
            continue;
        }

        // 7. GFM pipe table (header row + separator row).
        if (i + 1 < lines.size() && LineHasUnescapedPipe(line))
        {
            std::vector<MarkdownTableAlign> aligns;
            if (TryParseTableSeparator(lines[i + 1], aligns))
            {
                const auto headerCellsRaw = SplitTableCells(line);
                if (headerCellsRaw.size() == aligns.size())
                {
                    MarkdownBlock block;
                    block.type = MarkdownBlockType::Table;
                    block.tableAligns = std::move(aligns);
                    block.tableHeader.reserve(headerCellsRaw.size());
                    for (const auto& rawCell : headerCellsRaw)
                    {
                        MarkdownTableCell cell;
                        cell.spans = ParseInlineSpans(rawCell);
                        block.tableHeader.push_back(std::move(cell));
                    }

                    i += 2;
                    while (i < lines.size() && !IsBlankLine(lines[i]) && LineHasUnescapedPipe(lines[i]) && !StartsBlockConstruct(lines[i]))
                    {
                        const auto rowRaw = SplitTableCells(lines[i]);
                        std::vector<MarkdownTableCell> row;
                        row.reserve(block.tableHeader.size());
                        for (size_t col = 0; col < block.tableHeader.size(); ++col)
                        {
                            MarkdownTableCell cell;
                            if (col < rowRaw.size())
                            {
                                cell.spans = ParseInlineSpans(rowRaw[col]);
                            }
                            row.push_back(std::move(cell));
                        }
                        block.tableRows.push_back(std::move(row));
                        ++i;
                    }

                    doc.blocks.push_back(std::move(block));
                    continue;
                }
            }
        }

        // 8. Paragraph (or setext heading if followed by === / ---).
        std::wstring paragraph(TrimHorizontalSpace(line));
        ++i;
        bool emittedSetext = false;
        while (i < lines.size() && !IsBlankLine(lines[i]))
        {
            int setextLevel = 0;
            if (TryParseSetextUnderline(lines[i], setextLevel))
            {
                MarkdownBlock block;
                block.type = MarkdownBlockType::Heading;
                block.headingLevel = setextLevel;
                block.spans = ParseInlineSpans(paragraph);
                doc.blocks.push_back(std::move(block));
                ++i;
                emittedSetext = true;
                break;
            }
            if (StartsBlockConstruct(lines[i]))
            {
                break;
            }
            // Also break if next two lines start a GFM table.
            if (i + 1 < lines.size() && LineHasUnescapedPipe(lines[i]))
            {
                std::vector<MarkdownTableAlign> nextAligns;
                if (TryParseTableSeparator(lines[i + 1], nextAligns) &&
                    SplitTableCells(lines[i]).size() == nextAligns.size())
                {
                    break;
                }
            }
            if (!paragraph.empty())
            {
                paragraph.push_back(L' ');
            }
            paragraph.append(TrimHorizontalSpace(lines[i]));
            ++i;
        }

        if (!emittedSetext)
        {
            MarkdownBlock block;
            block.type = MarkdownBlockType::Paragraph;
            block.spans = ParseInlineSpans(paragraph);
            doc.blocks.push_back(std::move(block));
        }
    }

    return doc;
}
