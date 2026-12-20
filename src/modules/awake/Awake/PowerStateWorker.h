#pragma once

#include <windows.h>

#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

class PowerStateWorker
{
public:
    PowerStateWorker() = default;
    ~PowerStateWorker();

    PowerStateWorker(const PowerStateWorker&) = delete;
    PowerStateWorker& operator=(const PowerStateWorker&) = delete;
    PowerStateWorker(PowerStateWorker&&) = delete;
    PowerStateWorker& operator=(PowerStateWorker&&) = delete;

    void Start();
    void Stop() noexcept;
    void PostState(EXECUTION_STATE state);

private:
    void ThreadMain() noexcept;

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::optional<EXECUTION_STATE> m_pendingState;
    bool m_stop = false;
    std::thread m_thread;
};
