#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace peek
{
    enum class TokenKind : uint8_t
    {
        Plain = 0,
        Keyword,
        String,
        Comment,
        Number,
        Preprocessor
    };

    struct SyntaxToken
    {
        uint32_t start = 0;
        uint32_t length = 0;
        TokenKind kind = TokenKind::Plain;
    };

    struct TextLine
    {
        std::string text;
        std::vector<SyntaxToken> tokens;
    };

    struct TextDocument
    {
        bool ok = false;
        std::wstring encodingLabel;
        uint64_t totalFileBytes = 0;
        bool truncated = false;
        std::string fullUtf8;
        std::vector<TextLine> lines;
        std::wstring error;
    };

    TextDocument LoadTextDocument(const std::filesystem::path& path, size_t maxBytes = 2u * 1024u * 1024u);
    std::vector<SyntaxToken> TokenizeLine(const std::string& line, const std::wstring& extLower);
}
