#include "pch.h"

#include "MarkdownParser.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace
{
    std::wstring JoinSpanText(const std::vector<MarkdownInlineSpan>& spans)
    {
        std::wstring result;
        for (const auto& s : spans)
        {
            result.append(s.text);
        }
        return result;
    }

    const MarkdownInlineSpan* FindSpanWithText(const std::vector<MarkdownInlineSpan>& spans, std::wstring_view target)
    {
        for (const auto& s : spans)
        {
            if (s.text == target)
            {
                return &s;
            }
        }
        return nullptr;
    }
}

namespace SvgMarkdownUnitTests
{
    TEST_CLASS(MarkdownParserTests)
    {
    public:
        TEST_METHOD(ParsesAtxHeadings1Through6)
        {
            constexpr std::wstring_view kMd =
                L"# H1\n"
                L"## H2 ##\n"
                L"### H3\n"
                L"#### H4\n"
                L"##### H5\n"
                L"###### H6";

            const MarkdownDocument doc = ParseMarkdown(kMd);
            Assert::AreEqual(static_cast<size_t>(6), doc.blocks.size());
            for (int i = 0; i < 6; ++i)
            {
                Assert::AreEqual(static_cast<int>(MarkdownBlockType::Heading), static_cast<int>(doc.blocks[i].type));
                Assert::AreEqual(i + 1, doc.blocks[i].headingLevel);
                Assert::AreEqual(std::wstring(L"H") + std::to_wstring(i + 1), JoinSpanText(doc.blocks[i].spans));
            }
        }

        TEST_METHOD(ParsesSetextHeadings)
        {
            constexpr std::wstring_view kMd =
                L"Title One\n"
                L"=========\n\n"
                L"Title Two\n"
                L"---------";

            const MarkdownDocument doc = ParseMarkdown(kMd);
            Assert::AreEqual(static_cast<size_t>(2), doc.blocks.size());
            Assert::AreEqual(static_cast<int>(MarkdownBlockType::Heading), static_cast<int>(doc.blocks[0].type));
            Assert::AreEqual(1, doc.blocks[0].headingLevel);
            Assert::AreEqual(std::wstring(L"Title One"), JoinSpanText(doc.blocks[0].spans));
            Assert::AreEqual(static_cast<int>(MarkdownBlockType::Heading), static_cast<int>(doc.blocks[1].type));
            Assert::AreEqual(2, doc.blocks[1].headingLevel);
            Assert::AreEqual(std::wstring(L"Title Two"), JoinSpanText(doc.blocks[1].spans));
        }

        TEST_METHOD(ParsesInlineFormattingAndIntrawordUnderscores)
        {
            constexpr std::wstring_view kMd =
                L"**bold** __bold2__ *italic* _italic2_ ***both*** ~~strike~~ `code` foo_bar_baz";

            const MarkdownDocument doc = ParseMarkdown(kMd);
            Assert::AreEqual(static_cast<size_t>(1), doc.blocks.size());
            const auto& spans = doc.blocks[0].spans;

            const auto* bold = FindSpanWithText(spans, L"bold");
            Assert::IsNotNull(bold);
            Assert::IsTrue(HasInlineStyle(bold->style, MarkdownInlineStyle::Bold));

            const auto* bold2 = FindSpanWithText(spans, L"bold2");
            Assert::IsNotNull(bold2);
            Assert::IsTrue(HasInlineStyle(bold2->style, MarkdownInlineStyle::Bold));

            const auto* italic = FindSpanWithText(spans, L"italic");
            Assert::IsNotNull(italic);
            Assert::IsTrue(HasInlineStyle(italic->style, MarkdownInlineStyle::Italic));

            const auto* italic2 = FindSpanWithText(spans, L"italic2");
            Assert::IsNotNull(italic2);
            Assert::IsTrue(HasInlineStyle(italic2->style, MarkdownInlineStyle::Italic));

            const auto* both = FindSpanWithText(spans, L"both");
            Assert::IsNotNull(both);
            Assert::IsTrue(HasInlineStyle(both->style, MarkdownInlineStyle::Bold));
            Assert::IsTrue(HasInlineStyle(both->style, MarkdownInlineStyle::Italic));

            const auto* strike = FindSpanWithText(spans, L"strike");
            Assert::IsNotNull(strike);
            Assert::IsTrue(HasInlineStyle(strike->style, MarkdownInlineStyle::Strikethrough));

            const auto* code = FindSpanWithText(spans, L"code");
            Assert::IsNotNull(code);
            Assert::IsTrue(HasInlineStyle(code->style, MarkdownInlineStyle::Code));

            const std::wstring joined = JoinSpanText(spans);
            Assert::IsTrue(joined.find(L"foo_bar_baz") != std::wstring::npos);
            for (const auto& s : spans)
            {
                if (s.text.find(L"bar") != std::wstring::npos)
                {
                    Assert::IsFalse(HasInlineStyle(s.style, MarkdownInlineStyle::Italic));
                }
            }
        }

        TEST_METHOD(ParsesFencedAndIndentedCodeBlocks)
        {
            constexpr std::wstring_view kMd =
                L"```cpp\n"
                L"int x = 1;\n"
                L"```\n\n"
                L"~~~py\n"
                L"print('hi')\n"
                L"~~~\n\n"
                L"    indented line 1\n"
                L"    indented line 2";

            const MarkdownDocument doc = ParseMarkdown(kMd);
            Assert::AreEqual(static_cast<size_t>(3), doc.blocks.size());

            Assert::AreEqual(static_cast<int>(MarkdownBlockType::CodeBlock), static_cast<int>(doc.blocks[0].type));
            Assert::AreEqual(std::wstring(L"cpp"), doc.blocks[0].codeLanguage);
            Assert::AreEqual(std::wstring(L"int x = 1;"), doc.blocks[0].codeText);

            Assert::AreEqual(static_cast<int>(MarkdownBlockType::CodeBlock), static_cast<int>(doc.blocks[1].type));
            Assert::AreEqual(std::wstring(L"py"), doc.blocks[1].codeLanguage);
            Assert::AreEqual(std::wstring(L"print('hi')"), doc.blocks[1].codeText);

            Assert::AreEqual(static_cast<int>(MarkdownBlockType::CodeBlock), static_cast<int>(doc.blocks[2].type));
            Assert::AreEqual(std::wstring(L""), doc.blocks[2].codeLanguage);
            Assert::AreEqual(std::wstring(L"indented line 1\nindented line 2"), doc.blocks[2].codeText);
        }

        TEST_METHOD(ParsesBlockquotesListsAndTaskLists)
        {
            constexpr std::wstring_view kMd =
                L"> Outer quote\n"
                L"> > Nested quote\n\n"
                L"- Alpha\n"
                L"  * Beta\n"
                L"+ Gamma\n\n"
                L"1. First\n"
                L"2. Second\n\n"
                L"- [ ] Todo\n"
                L"- [x] Done";

            const MarkdownDocument doc = ParseMarkdown(kMd);
            Assert::AreEqual(static_cast<size_t>(9), doc.blocks.size());

            Assert::AreEqual(static_cast<int>(MarkdownBlockType::Blockquote), static_cast<int>(doc.blocks[0].type));
            Assert::AreEqual(1, doc.blocks[0].blockquoteDepth);
            Assert::AreEqual(static_cast<int>(MarkdownBlockType::Blockquote), static_cast<int>(doc.blocks[1].type));
            Assert::AreEqual(2, doc.blocks[1].blockquoteDepth);

            Assert::AreEqual(static_cast<int>(MarkdownListKind::Unordered), static_cast<int>(doc.blocks[2].listKind));
            Assert::AreEqual(0, doc.blocks[2].listDepth);
            Assert::AreEqual(static_cast<int>(MarkdownListKind::Unordered), static_cast<int>(doc.blocks[3].listKind));
            Assert::AreEqual(1, doc.blocks[3].listDepth);
            Assert::AreEqual(static_cast<int>(MarkdownListKind::Unordered), static_cast<int>(doc.blocks[4].listKind));

            Assert::AreEqual(static_cast<int>(MarkdownListKind::Ordered), static_cast<int>(doc.blocks[5].listKind));
            Assert::AreEqual(1, doc.blocks[5].orderedIndex);
            Assert::AreEqual(static_cast<int>(MarkdownListKind::Ordered), static_cast<int>(doc.blocks[6].listKind));
            Assert::AreEqual(2, doc.blocks[6].orderedIndex);

            Assert::AreEqual(static_cast<int>(MarkdownListKind::Task), static_cast<int>(doc.blocks[7].listKind));
            Assert::IsFalse(doc.blocks[7].taskChecked);
            Assert::AreEqual(std::wstring(L"Todo"), JoinSpanText(doc.blocks[7].spans));

            Assert::AreEqual(static_cast<int>(MarkdownListKind::Task), static_cast<int>(doc.blocks[8].listKind));
            Assert::IsTrue(doc.blocks[8].taskChecked);
            Assert::AreEqual(std::wstring(L"Done"), JoinSpanText(doc.blocks[8].spans));
        }

        TEST_METHOD(ParsesGfmTableWithAlignmentsAndEscapedPipe)
        {
            constexpr std::wstring_view kMd =
                L"| Name | Center | Amount |\n"
                L"| :--- | :---: | ---: |\n"
                L"| A\\|B | **mid** | 42 |";

            const MarkdownDocument doc = ParseMarkdown(kMd);
            Assert::AreEqual(static_cast<size_t>(1), doc.blocks.size());
            const auto& table = doc.blocks[0];
            Assert::AreEqual(static_cast<int>(MarkdownBlockType::Table), static_cast<int>(table.type));
            Assert::AreEqual(static_cast<size_t>(3), table.tableAligns.size());
            Assert::AreEqual(static_cast<int>(MarkdownTableAlign::Left), static_cast<int>(table.tableAligns[0]));
            Assert::AreEqual(static_cast<int>(MarkdownTableAlign::Center), static_cast<int>(table.tableAligns[1]));
            Assert::AreEqual(static_cast<int>(MarkdownTableAlign::Right), static_cast<int>(table.tableAligns[2]));

            Assert::AreEqual(static_cast<size_t>(1), table.tableRows.size());
            Assert::AreEqual(std::wstring(L"A|B"), JoinSpanText(table.tableRows[0][0].spans));
            const auto* mid = FindSpanWithText(table.tableRows[0][1].spans, L"mid");
            Assert::IsNotNull(mid);
            Assert::IsTrue(HasInlineStyle(mid->style, MarkdownInlineStyle::Bold));
            Assert::AreEqual(std::wstring(L"42"), JoinSpanText(table.tableRows[0][2].spans));
        }

        TEST_METHOD(ParsesHorizontalRulesLinksImagesAndEscapes)
        {
            constexpr std::wstring_view kMd =
                L"---\n\n"
                L"***\n\n"
                L"___\n\n"
                L"See [**Docs**](https://example.com/a_(b)) and ![Logo](logo.png) and \\*literal\\*.";

            const MarkdownDocument doc = ParseMarkdown(kMd);
            Assert::AreEqual(static_cast<size_t>(4), doc.blocks.size());
            Assert::AreEqual(static_cast<int>(MarkdownBlockType::HorizontalRule), static_cast<int>(doc.blocks[0].type));
            Assert::AreEqual(static_cast<int>(MarkdownBlockType::HorizontalRule), static_cast<int>(doc.blocks[1].type));
            Assert::AreEqual(static_cast<int>(MarkdownBlockType::HorizontalRule), static_cast<int>(doc.blocks[2].type));

            const auto& spans = doc.blocks[3].spans;
            const auto* link = FindSpanWithText(spans, L"Docs");
            Assert::IsNotNull(link);
            Assert::IsTrue(HasInlineStyle(link->style, MarkdownInlineStyle::Link));
            Assert::IsTrue(HasInlineStyle(link->style, MarkdownInlineStyle::Bold));
            Assert::AreEqual(std::wstring(L"https://example.com/a_(b)"), link->url);

            const auto* img = FindSpanWithText(spans, L"Logo");
            Assert::IsNotNull(img);
            Assert::IsTrue(HasInlineStyle(img->style, MarkdownInlineStyle::Image));
            Assert::AreEqual(std::wstring(L"logo.png"), img->url);

            const std::wstring joined = JoinSpanText(spans);
            Assert::IsTrue(joined.find(L"*literal*") != std::wstring::npos);
        }

        TEST_METHOD(StripsUtf8BomNormalizesCrlfAndHandlesEmptyOrMalformed)
        {
            const std::string bomAndCrlf = "\xEF\xBB\xBF# Caf\xC3\xA9\r\n\r\nLine 1\rLine 2";
            const MarkdownDocument doc = ParseMarkdownUtf8(bomAndCrlf);
            Assert::AreEqual(static_cast<size_t>(2), doc.blocks.size());
            Assert::AreEqual(static_cast<int>(MarkdownBlockType::Heading), static_cast<int>(doc.blocks[0].type));
            Assert::AreEqual(std::wstring(L"Caf\u00E9"), JoinSpanText(doc.blocks[0].spans));
            Assert::AreEqual(std::wstring(L"Line 1 Line 2"), JoinSpanText(doc.blocks[1].spans));

            Assert::IsTrue(ParseMarkdownUtf8("").blocks.empty());
            Assert::IsTrue(ParseMarkdown(L"   \n\t\r\n  ").blocks.empty());

            // Malformed unclosed inline markers and unclosed code fence should not crash.
            const MarkdownDocument unclosed = ParseMarkdown(L"*unclosed **bold `code [link\n\n```cpp\nint a;");
            Assert::AreEqual(static_cast<size_t>(2), unclosed.blocks.size());
            Assert::AreEqual(static_cast<int>(MarkdownBlockType::CodeBlock), static_cast<int>(unclosed.blocks[1].type));
            Assert::AreEqual(std::wstring(L"int a;"), unclosed.blocks[1].codeText);
        }
    };
}
