#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace peek
{
    struct SqliteTablePreview
    {
        std::string nameUtf8;
        int64_t rowCount = 0;
        std::vector<std::string> columns;
        std::vector<std::vector<std::string>> rows;
    };

    struct SqliteDatabaseInfo
    {
        bool ok = false;
        std::vector<SqliteTablePreview> tables;
        std::wstring error;
    };

    SqliteDatabaseInfo ReadSqliteDatabase(const std::filesystem::path& path, size_t maxRowsPerTable = 200);
}
