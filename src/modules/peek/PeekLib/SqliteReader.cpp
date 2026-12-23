#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "SqliteReader.h"

#include <algorithm>

namespace peek
{
    namespace
    {
        struct sqlite3;
        struct sqlite3_stmt;

        constexpr int kSqliteOk = 0;
        constexpr int kSqliteRow = 100;
        constexpr int kSqliteOpenReadOnly = 0x00000001;

        using FnOpenV2 = int(__cdecl*)(const char*, sqlite3**, int, const char*);
        using FnClose = int(__cdecl*)(sqlite3*);
        using FnPrepareV2 = int(__cdecl*)(sqlite3*, const char*, int, sqlite3_stmt**, const char**);
        using FnStep = int(__cdecl*)(sqlite3_stmt*);
        using FnFinalize = int(__cdecl*)(sqlite3_stmt*);
        using FnColCount = int(__cdecl*)(sqlite3_stmt*);
        using FnColName = const char* (__cdecl*)(sqlite3_stmt*, int);
        using FnColText = const unsigned char* (__cdecl*)(sqlite3_stmt*, int);
        using FnColInt64 = int64_t(__cdecl*)(sqlite3_stmt*, int);

        struct SqliteApi
        {
            HMODULE module = nullptr;
            FnOpenV2 open_v2 = nullptr;
            FnClose close = nullptr;
            FnPrepareV2 prepare_v2 = nullptr;
            FnStep step = nullptr;
            FnFinalize finalize = nullptr;
            FnColCount column_count = nullptr;
            FnColName column_name = nullptr;
            FnColText column_text = nullptr;
            FnColInt64 column_int64 = nullptr;

            bool EnsureLoaded() noexcept
            {
                if (module != nullptr) return open_v2 != nullptr;
                module = LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                if (!module) return false;
                open_v2 = reinterpret_cast<FnOpenV2>(GetProcAddress(module, "sqlite3_open_v2"));
                close = reinterpret_cast<FnClose>(GetProcAddress(module, "sqlite3_close"));
                prepare_v2 = reinterpret_cast<FnPrepareV2>(GetProcAddress(module, "sqlite3_prepare_v2"));
                step = reinterpret_cast<FnStep>(GetProcAddress(module, "sqlite3_step"));
                finalize = reinterpret_cast<FnFinalize>(GetProcAddress(module, "sqlite3_finalize"));
                column_count = reinterpret_cast<FnColCount>(GetProcAddress(module, "sqlite3_column_count"));
                column_name = reinterpret_cast<FnColName>(GetProcAddress(module, "sqlite3_column_name"));
                column_text = reinterpret_cast<FnColText>(GetProcAddress(module, "sqlite3_column_text"));
                column_int64 = reinterpret_cast<FnColInt64>(GetProcAddress(module, "sqlite3_column_int64"));
                return open_v2 && close && prepare_v2 && step && finalize && column_count && column_name && column_text && column_int64;
            }
        };

        std::string WideToUtf8(std::wstring_view w)
        {
            if (w.empty()) return {};
            const int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
            if (len <= 0) return {};
            std::string out(static_cast<size_t>(len), '\0');
            WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
            return out;
        }

        std::string EscapeIdent(const std::string& name)
        {
            std::string out;
            out.reserve(name.size() + 2);
            for (char c : name)
            {
                if (c == '"') out.push_back('"');
                out.push_back(c);
            }
            return out;
        }
    }

    SqliteDatabaseInfo ReadSqliteDatabase(const std::filesystem::path& path, size_t maxRowsPerTable)
    {
        SqliteDatabaseInfo out;
        static SqliteApi api;
        if (!api.EnsureLoaded())
        {
            out.error = L"winsqlite3.dll is not available on this system.";
            return out;
        }

        const std::string pathUtf8 = WideToUtf8(path.wstring());
        sqlite3* db = nullptr;
        if (api.open_v2(pathUtf8.c_str(), &db, kSqliteOpenReadOnly, nullptr) != kSqliteOk || !db)
        {
            if (db) api.close(db);
            out.error = L"Unable to open SQLite database (file may be encrypted or invalid).";
            return out;
        }

        sqlite3_stmt* tblStmt = nullptr;
        const char* listSql = "SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%' ORDER BY name LIMIT 64";
        if (api.prepare_v2(db, listSql, -1, &tblStmt, nullptr) == kSqliteOk && tblStmt)
        {
            while (api.step(tblStmt) == kSqliteRow)
            {
                const unsigned char* nameText = api.column_text(tblStmt, 0);
                if (!nameText) continue;
                SqliteTablePreview preview;
                preview.nameUtf8 = reinterpret_cast<const char*>(nameText);
                out.tables.push_back(std::move(preview));
            }
            api.finalize(tblStmt);
        }

        for (auto& tbl : out.tables)
        {
            const std::string escaped = EscapeIdent(tbl.nameUtf8);
            const std::string countSql = "SELECT COUNT(*) FROM \"" + escaped + "\"";
            sqlite3_stmt* cntStmt = nullptr;
            if (api.prepare_v2(db, countSql.c_str(), -1, &cntStmt, nullptr) == kSqliteOk && cntStmt)
            {
                if (api.step(cntStmt) == kSqliteRow)
                {
                    tbl.rowCount = api.column_int64(cntStmt, 0);
                }
                api.finalize(cntStmt);
            }

            const std::string rowsSql = "SELECT * FROM \"" + escaped + "\" LIMIT " + std::to_string(maxRowsPerTable);
            sqlite3_stmt* rowStmt = nullptr;
            if (api.prepare_v2(db, rowsSql.c_str(), -1, &rowStmt, nullptr) == kSqliteOk && rowStmt)
            {
                const int colCount = std::min(api.column_count(rowStmt), 32);
                for (int c = 0; c < colCount; ++c)
                {
                    const char* colName = api.column_name(rowStmt, c);
                    tbl.columns.emplace_back(colName ? colName : "");
                }
                while (api.step(rowStmt) == kSqliteRow)
                {
                    std::vector<std::string> row;
                    row.reserve(static_cast<size_t>(colCount));
                    for (int c = 0; c < colCount; ++c)
                    {
                        const unsigned char* text = api.column_text(rowStmt, c);
                        std::string cell = text ? reinterpret_cast<const char*>(text) : "NULL";
                        if (cell.size() > 160)
                        {
                            cell.resize(157);
                            cell.append("...");
                        }
                        row.push_back(std::move(cell));
                    }
                    tbl.rows.push_back(std::move(row));
                }
                api.finalize(rowStmt);
            }
        }

        api.close(db);
        out.ok = true;
        return out;
    }
}
