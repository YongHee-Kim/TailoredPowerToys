#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

enum class MarkdownInlineStyle : uint8_t
{
    None = 0,
    Bold = 1u << 0,
    Italic = 1u << 1,
    Strikethrough = 1u << 2,
    Code = 1u << 3,
    Link = 1u << 4,
    Image = 1u << 5,
};

constexpr bool HasInlineStyle(uint8_t mask, MarkdownInlineStyle flag) noexcept
{
    return (mask & static_cast<uint8_t>(flag)) != 0;
}

constexpr uint8_t AddInlineStyle(uint8_t mask, MarkdownInlineStyle flag) noexcept
{
    return static_cast<uint8_t>(mask | static_cast<uint8_t>(flag));
}

struct MarkdownInlineSpan
{
    std::wstring text;
    std::wstring url;
    uint8_t style{ 0 };
};

enum class MarkdownBlockType : uint8_t
{
    Heading,
    Paragraph,
    CodeBlock,
    Blockquote,
    ListItem,
    HorizontalRule,
    Table,
};

enum class MarkdownListKind : uint8_t
{
    None = 0,
    Unordered,
    Ordered,
    Task,
};

enum class MarkdownTableAlign : uint8_t
{
    Left = 0,
    Center,
    Right,
};

struct MarkdownTableCell
{
    std::vector<MarkdownInlineSpan> spans;
};

struct MarkdownBlock
{
    MarkdownBlockType type{ MarkdownBlockType::Paragraph };
    int headingLevel{ 0 };
    std::wstring codeLanguage;
    std::wstring codeText;
    int blockquoteDepth{ 0 };
    MarkdownListKind listKind{ MarkdownListKind::None };
    int listDepth{ 0 };
    int orderedIndex{ 0 };
    bool taskChecked{ false };
    std::vector<MarkdownInlineSpan> spans;
    std::vector<MarkdownTableAlign> tableAligns;
    std::vector<MarkdownTableCell> tableHeader;
    std::vector<std::vector<MarkdownTableCell>> tableRows;
};

struct MarkdownDocument
{
    std::vector<MarkdownBlock> blocks;
};

std::wstring DecodeUtf8ToWide(std::string_view utf8Input);
MarkdownDocument ParseMarkdownUtf8(std::string_view utf8Input);
MarkdownDocument ParseMarkdown(std::wstring_view input);
