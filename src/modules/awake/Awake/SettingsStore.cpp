#include "pch.h"
#include "SettingsStore.h"

#include <common/SettingsAPI/settings_helpers.h>
#include <common/logger/logger.h>
#include <common/utils/winapi_error.h>

namespace
{
    std::string WideToUtf8(const std::wstring& text)
    {
        if (text.empty())
        {
            return {};
        }
        const int needed = WideCharToMultiByte(
            CP_UTF8,
            0,
            text.data(),
            static_cast<int>(text.size()),
            nullptr,
            0,
            nullptr,
            nullptr);
        if (needed <= 0)
        {
            return {};
        }
        std::string result(static_cast<size_t>(needed), '\0');
        const int written = WideCharToMultiByte(
            CP_UTF8,
            0,
            text.data(),
            static_cast<int>(text.size()),
            result.data(),
            needed,
            nullptr,
            nullptr);
        if (written <= 0)
        {
            return {};
        }
        return result;
    }

    std::wstring Utf8ToWide(const std::string& bytes)
    {
        if (bytes.empty())
        {
            return {};
        }
        size_t offset = 0;
        if (bytes.size() >= 3 &&
            static_cast<unsigned char>(bytes[0]) == 0xEF &&
            static_cast<unsigned char>(bytes[1]) == 0xBB &&
            static_cast<unsigned char>(bytes[2]) == 0xBF)
        {
            offset = 3;
        }
        const size_t len = bytes.size() - offset;
        if (len == 0)
        {
            return {};
        }
        const int needed = MultiByteToWideChar(
            CP_UTF8,
            0,
            bytes.data() + offset,
            static_cast<int>(len),
            nullptr,
            0);
        if (needed <= 0)
        {
            return {};
        }
        std::wstring result(static_cast<size_t>(needed), L'\0');
        const int written = MultiByteToWideChar(
            CP_UTF8,
            0,
            bytes.data() + offset,
            static_cast<int>(len),
            result.data(),
            needed);
        if (written <= 0)
        {
            return {};
        }
        return result;
    }
}

SettingsStore::SettingsStore() :
    m_path(PTSettingsHelper::get_module_save_file_location(L"Awake"))
{
}

SettingsStore::~SettingsStore()
{
    StopWatching();
}

const std::wstring& SettingsStore::Path() const noexcept
{
    return m_path;
}

bool SettingsStore::EnsureExists() const
{
    std::error_code ec;
    const std::filesystem::path filePath(m_path);
    const std::filesystem::path parent = filePath.parent_path();
    if (!parent.empty() && !std::filesystem::exists(parent, ec))
    {
        std::filesystem::create_directories(parent, ec);
        if (ec)
        {
            Logger::error(L"Failed to create Awake settings directory '{}': {}", parent.wstring(), ec.value());
            return false;
        }
    }

    if (std::filesystem::exists(filePath, ec) && !ec)
    {
        return true;
    }

    const AwakeLogic::AwakeSettings defaults;
    return WriteTextAtomically(AwakeLogic::SerializeAwakeSettingsJson(defaults));
}

AwakeLogic::AwakeSettings SettingsStore::Load() const
{
    std::ifstream file(m_path, std::ios::binary);
    if (!file.is_open())
    {
        return AwakeLogic::AwakeSettings{};
    }

    std::string raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (raw.empty())
    {
        return AwakeLogic::AwakeSettings{};
    }

    return AwakeLogic::ParseAwakeSettingsJson(Utf8ToWide(raw));
}

bool SettingsStore::WriteTextAtomically(const std::wstring& content) const
{
    std::error_code ec;
    const std::filesystem::path filePath(m_path);
    const std::filesystem::path parent = filePath.parent_path();
    if (!parent.empty() && !std::filesystem::exists(parent, ec))
    {
        std::filesystem::create_directories(parent, ec);
    }

    const std::string utf8 = WideToUtf8(content);
    const std::wstring tempPath = m_path + L".tmp";

    wil::unique_hfile file(CreateFileW(
        tempPath.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr));
    if (!file)
    {
        Logger::error(L"Failed to open temp settings file '{}': {}", tempPath, get_last_error_or_default(GetLastError()));
        return false;
    }

    size_t totalWritten = 0;
    while (totalWritten < utf8.size())
    {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(utf8.size() - totalWritten, 65536));
        DWORD written = 0;
        if (!WriteFile(file.get(), utf8.data() + totalWritten, chunk, &written, nullptr) || written == 0)
        {
            Logger::error(L"Failed to write temp settings file '{}': {}", tempPath, get_last_error_or_default(GetLastError()));
            file.reset();
            DeleteFileW(tempPath.c_str());
            return false;
        }
        totalWritten += written;
    }

    FlushFileBuffers(file.get());
    file.reset();

    if (!MoveFileExW(tempPath.c_str(), m_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        Logger::error(L"Failed to replace settings file '{}': {}", m_path, get_last_error_or_default(GetLastError()));
        DeleteFileW(tempPath.c_str());
        return false;
    }

    return true;
}

bool SettingsStore::Save(const AwakeLogic::AwakeSettings& settings)
{
    m_suppressUntilTick.store(GetTickCount64() + kSelfWriteSuppressionMs, std::memory_order_release);
    const bool ok = WriteTextAtomically(AwakeLogic::SerializeAwakeSettingsJson(settings));
    m_suppressUntilTick.store(GetTickCount64() + kSelfWriteSuppressionMs, std::memory_order_release);
    return ok;
}

void SettingsStore::StartWatching(std::function<void()> onExternalChange)
{
    StopWatching();
    EnsureExists();
    m_watcher = std::make_unique<FileWatcher>(m_path, [this, callback = std::move(onExternalChange)]() {
        const ULONGLONG suppressUntil = m_suppressUntilTick.load(std::memory_order_acquire);
        if (GetTickCount64() < suppressUntil)
        {
            return;
        }
        if (callback)
        {
            callback();
        }
    });
}

void SettingsStore::StopWatching() noexcept
{
    m_watcher.reset();
}
