#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "FileClassifier.h"
#include "TextCodeLoader.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <unordered_set>

namespace peek
{
    namespace
    {
        std::string WideToUtf8(std::wstring_view w)
        {
            if (w.empty()) return {};
            const int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
            if (len <= 0) return {};
            std::string out(static_cast<size_t>(len), '\0');
            WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
            return out;
        }

        std::string CodePageToUtf8(const char* data, size_t len, UINT codePage, DWORD flags)
        {
            if (len == 0) return {};
            const int wlen = MultiByteToWideChar(codePage, flags, data, static_cast<int>(len), nullptr, 0);
            if (wlen <= 0) return {};
            std::wstring w(static_cast<size_t>(wlen), L'\0');
            MultiByteToWideChar(codePage, flags, data, static_cast<int>(len), w.data(), wlen);
            return WideToUtf8(w);
        }

        enum class LangFamily
        {
            None,
            CFamily,
            Python,
            Script,
            Json,
            Markup,
            Config,
            Sql
        };

        LangFamily DetectFamily(const std::wstring& ext)
        {
            if (ext == L".c" || ext == L".cc" || ext == L".cpp" || ext == L".cxx" || ext == L".h" || ext == L".hh" ||
                ext == L".hpp" || ext == L".hxx" || ext == L".inl" || ext == L".cs" || ext == L".java" || ext == L".kt" ||
                ext == L".js" || ext == L".jsx" || ext == L".ts" || ext == L".tsx" || ext == L".mjs" || ext == L".cjs" ||
                ext == L".go" || ext == L".rs" || ext == L".swift" || ext == L".proto" || ext == L".idl")
            {
                return LangFamily::CFamily;
            }
            if (ext == L".py" || ext == L".pyw") return LangFamily::Python;
            if (ext == L".ps1" || ext == L".psm1" || ext == L".psd1" || ext == L".sh" || ext == L".bash" || ext == L".zsh" || ext == L".rb")
            {
                return LangFamily::Script;
            }
            if (ext == L".json" || ext == L".jsonc") return LangFamily::Json;
            if (ext == L".xml" || ext == L".xaml" || ext == L".html" || ext == L".htm" || ext == L".csproj" || ext == L".vcxproj" || ext == L".props" || ext == L".targets" || ext == L".slnx")
            {
                return LangFamily::Markup;
            }
            if (ext == L".yaml" || ext == L".yml" || ext == L".toml" || ext == L".ini" || ext == L".cfg" || ext == L".conf" || ext == L".env")
            {
                return LangFamily::Config;
            }
            if (ext == L".sql") return LangFamily::Sql;
            return LangFamily::None;
        }

        const std::unordered_set<std::string_view>& KeywordsFor(LangFamily fam)
        {
            static const std::unordered_set<std::string_view> kEmpty;
            static const std::unordered_set<std::string_view> kC = {
                "if", "else", "for", "while", "do", "switch", "case", "default", "break", "continue",
                "return", "struct", "class", "enum", "union", "namespace", "using", "template", "typename",
                "public", "private", "protected", "virtual", "override", "final", "const", "constexpr",
                "static", "inline", "extern", "volatile", "mutable", "auto", "void", "bool", "char",
                "wchar_t", "int", "long", "short", "float", "double", "unsigned", "signed", "true", "false",
                "nullptr", "null", "new", "delete", "try", "catch", "throw", "noexcept", "sizeof", "alignas",
                "function", "let", "var", "import", "export", "from", "async", "await", "fn", "pub", "mut",
                "impl", "trait", "match", "package", "interface", "extends", "implements", "this", "super"
            };
            static const std::unordered_set<std::string_view> kPy = {
                "def", "class", "return", "if", "elif", "else", "for", "while", "break", "continue", "pass",
                "import", "from", "as", "try", "except", "finally", "raise", "with", "lambda", "yield",
                "and", "or", "not", "in", "is", "True", "False", "None", "async", "await", "global", "nonlocal"
            };
            static const std::unordered_set<std::string_view> kSh = {
                "if", "then", "else", "elif", "fi", "for", "foreach", "while", "do", "done", "case", "esac",
                "function", "return", "param", "try", "catch", "finally", "throw", "break", "continue",
                "true", "false", "null", "local", "export", "end", "def", "class", "module"
            };
            static const std::unordered_set<std::string_view> kJson = { "true", "false", "null" };
            static const std::unordered_set<std::string_view> kSql = {
                "SELECT", "FROM", "WHERE", "INSERT", "INTO", "VALUES", "UPDATE", "SET", "DELETE",
                "CREATE", "TABLE", "DROP", "ALTER", "JOIN", "INNER", "LEFT", "RIGHT", "ON", "AND", "OR",
                "NOT", "NULL", "ORDER", "BY", "GROUP", "HAVING", "LIMIT", "AS", "DISTINCT", "PRIMARY", "KEY",
                "select", "from", "where", "insert", "into", "values", "update", "set", "delete",
                "create", "table", "drop", "alter", "join", "inner", "left", "right", "on", "and", "or",
                "not", "null", "order", "by", "group", "having", "limit", "as", "distinct", "primary", "key"
            };

            switch (fam)
            {
            case LangFamily::CFamily: return kC;
            case LangFamily::Python: return kPy;
            case LangFamily::Script: return kSh;
            case LangFamily::Json: return kJson;
            case LangFamily::Sql: return kSql;
            default: return kEmpty;
            }
        }

        bool IsIdentStart(char c) noexcept
        {
            const auto u = static_cast<unsigned char>(c);
            return std::isalpha(u) != 0 || u == '_';
        }

        bool IsIdentChar(char c) noexcept
        {
            const auto u = static_cast<unsigned char>(c);
            return std::isalnum(u) != 0 || u == '_';
        }
    }

    std::vector<SyntaxToken> TokenizeLine(const std::string& line, const std::wstring& extLower)
    {
        std::vector<SyntaxToken> tokens;
        const LangFamily fam = DetectFamily(extLower);
        if (fam == LangFamily::None || line.empty())
        {
            return tokens;
        }

        const auto& keywords = KeywordsFor(fam);
        const size_t n = line.size();
        size_t i = 0;

        // Preprocessor line in C family
        if (fam == LangFamily::CFamily)
        {
            size_t ws = 0;
            while (ws < n && (line[ws] == ' ' || line[ws] == '\t')) ++ws;
            if (ws < n && line[ws] == '#')
            {
                tokens.push_back({ static_cast<uint32_t>(ws), static_cast<uint32_t>(n - ws), TokenKind::Preprocessor });
                return tokens;
            }
        }

        while (i < n)
        {
            const char c = line[i];

            // Line comments
            if (((fam == LangFamily::CFamily || fam == LangFamily::Json) && c == '/' && i + 1 < n && line[i + 1] == '/') ||
                ((fam == LangFamily::Python || fam == LangFamily::Script || fam == LangFamily::Config) && c == '#') ||
                (fam == LangFamily::Sql && c == '-' && i + 1 < n && line[i + 1] == '-') ||
                (fam == LangFamily::Config && c == ';'))
            {
                tokens.push_back({ static_cast<uint32_t>(i), static_cast<uint32_t>(n - i), TokenKind::Comment });
                break;
            }

            // Markup comments or tags
            if (fam == LangFamily::Markup && c == '<')
            {
                if (line.compare(i, 4, "<!--") == 0)
                {
                    const size_t end = line.find("-->", i + 4);
                    const size_t stop = (end == std::string::npos) ? n : end + 3;
                    tokens.push_back({ static_cast<uint32_t>(i), static_cast<uint32_t>(stop - i), TokenKind::Comment });
                    i = stop;
                    continue;
                }
                size_t j = i + 1;
                if (j < n && (line[j] == '/' || line[j] == '?')) ++j;
                while (j < n && (IsIdentChar(line[j]) || line[j] == ':' || line[j] == '-' || line[j] == '.')) ++j;
                if (j > i + 1)
                {
                    tokens.push_back({ static_cast<uint32_t>(i), static_cast<uint32_t>(j - i), TokenKind::Keyword });
                    i = j;
                    continue;
                }
            }

            // Strings
            if (c == '"' || c == '\'')
            {
                const char quote = c;
                size_t j = i + 1;
                while (j < n)
                {
                    if (line[j] == '\\' && j + 1 < n)
                    {
                        j += 2;
                        continue;
                    }
                    if (line[j] == quote)
                    {
                        ++j;
                        break;
                    }
                    ++j;
                }
                tokens.push_back({ static_cast<uint32_t>(i), static_cast<uint32_t>(j - i), TokenKind::String });
                i = j;
                continue;
            }

            // Numbers
            if (std::isdigit(static_cast<unsigned char>(c)) && (i == 0 || !IsIdentChar(line[i - 1])))
            {
                size_t j = i + 1;
                while (j < n && (std::isxdigit(static_cast<unsigned char>(line[j])) || line[j] == '.' || line[j] == 'x' || line[j] == 'X' || line[j] == 'b' || line[j] == 'B' || line[j] == '_' || line[j] == 'u' || line[j] == 'U' || line[j] == 'f' || line[j] == 'L'))
                {
                    ++j;
                }
                tokens.push_back({ static_cast<uint32_t>(i), static_cast<uint32_t>(j - i), TokenKind::Number });
                i = j;
                continue;
            }

            // Identifiers / keywords
            if (IsIdentStart(c))
            {
                size_t j = i + 1;
                while (j < n && IsIdentChar(line[j])) ++j;
                const std::string_view word(line.data() + i, j - i);
                if (keywords.contains(word))
                {
                    tokens.push_back({ static_cast<uint32_t>(i), static_cast<uint32_t>(j - i), TokenKind::Keyword });
                }
                i = j;
                continue;
            }

            ++i;
        }
        return tokens;
    }

    TextDocument LoadTextDocument(const std::filesystem::path& path, size_t maxBytes)
    {
        TextDocument doc;
        std::error_code ec;
        doc.totalFileBytes = std::filesystem::file_size(path, ec);
        if (ec)
        {
            doc.error = L"Unable to read file size.";
            return doc;
        }

        std::ifstream ifs(path, std::ios::binary);
        if (!ifs)
        {
            doc.error = L"Unable to open file.";
            return doc;
        }

        const size_t toRead = static_cast<size_t>(std::min<uint64_t>(doc.totalFileBytes, maxBytes));
        doc.truncated = doc.totalFileBytes > maxBytes;
        std::string raw(toRead, '\0');
        if (toRead > 0)
        {
            ifs.read(raw.data(), static_cast<std::streamsize>(toRead));
            raw.resize(static_cast<size_t>(ifs.gcount()));
        }

        const auto* bytes = reinterpret_cast<const unsigned char*>(raw.data());
        if (raw.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
        {
            doc.encodingLabel = L"UTF-8 BOM";
            doc.fullUtf8.assign(raw.data() + 3, raw.size() - 3);
        }
        else if (raw.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE)
        {
            doc.encodingLabel = L"UTF-16 LE";
            const size_t wcount = (raw.size() - 2) / 2;
            std::wstring w(reinterpret_cast<const wchar_t*>(raw.data() + 2), wcount);
            doc.fullUtf8 = WideToUtf8(w);
        }
        else if (raw.size() >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF)
        {
            doc.encodingLabel = L"UTF-16 BE";
            const size_t wcount = (raw.size() - 2) / 2;
            std::wstring w;
            w.reserve(wcount);
            for (size_t i = 0; i < wcount; ++i)
            {
                const wchar_t ch = static_cast<wchar_t>((static_cast<uint16_t>(bytes[2 + i * 2]) << 8) | bytes[3 + i * 2]);
                w.push_back(ch);
            }
            doc.fullUtf8 = WideToUtf8(w);
        }
        else
        {
            // Validate UTF-8 strictly; fall back to ANSI if invalid.
            const int valid = raw.empty() ? 1 : MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
            if (valid > 0)
            {
                doc.encodingLabel = L"UTF-8";
                doc.fullUtf8 = std::move(raw);
            }
            else
            {
                doc.encodingLabel = L"ANSI";
                doc.fullUtf8 = CodePageToUtf8(raw.data(), raw.size(), CP_ACP, 0);
            }
        }

        const std::wstring ext = NormalizedExtension(path);
        const bool tokenize = doc.fullUtf8.size() <= 512u * 1024u;
        size_t pos = 0;
        constexpr size_t kMaxLines = 50000;
        while (pos <= doc.fullUtf8.size() && doc.lines.size() < kMaxLines)
        {
            size_t nl = doc.fullUtf8.find('\n', pos);
            const bool last = (nl == std::string::npos);
            if (last) nl = doc.fullUtf8.size();

            size_t end = nl;
            if (end > pos && doc.fullUtf8[end - 1] == '\r')
            {
                --end;
            }
            TextLine line;
            line.text.assign(doc.fullUtf8.data() + pos, end - pos);
            if (tokenize)
            {
                line.tokens = TokenizeLine(line.text, ext);
            }
            doc.lines.push_back(std::move(line));
            if (last) break;
            pos = nl + 1;
        }
        if (doc.lines.size() >= kMaxLines)
        {
            doc.truncated = true;
        }

        doc.ok = true;
        return doc;
    }
}
