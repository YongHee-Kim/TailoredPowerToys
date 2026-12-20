#pragma once

#include "AwakeLogic.h"

#include <common/SettingsAPI/FileWatcher.h>

#include <atomic>
#include <functional>
#include <memory>
#include <string>

class SettingsStore
{
public:
    SettingsStore();
    ~SettingsStore();

    SettingsStore(const SettingsStore&) = delete;
    SettingsStore& operator=(const SettingsStore&) = delete;
    SettingsStore(SettingsStore&&) = delete;
    SettingsStore& operator=(SettingsStore&&) = delete;

    const std::wstring& Path() const noexcept;
    bool EnsureExists() const;
    AwakeLogic::AwakeSettings Load() const;
    bool Save(const AwakeLogic::AwakeSettings& settings);

    void StartWatching(std::function<void()> onExternalChange);
    void StopWatching() noexcept;

private:
    static constexpr ULONGLONG kSelfWriteSuppressionMs = 500;

    bool WriteTextAtomically(const std::wstring& content) const;

    std::wstring m_path;
    std::atomic<ULONGLONG> m_suppressUntilTick{ 0 };
    std::unique_ptr<FileWatcher> m_watcher;
};
