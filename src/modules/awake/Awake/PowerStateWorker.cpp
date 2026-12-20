#include "pch.h"
#include "PowerStateWorker.h"

#include <common/logger/logger.h>

PowerStateWorker::~PowerStateWorker()
{
    Stop();
}

void PowerStateWorker::Start()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_thread.joinable())
    {
        return;
    }
    m_stop = false;
    m_pendingState = ES_CONTINUOUS;
    m_thread = std::thread(&PowerStateWorker::ThreadMain, this);
}

void PowerStateWorker::Stop() noexcept
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stop = true;
    }
    m_cv.notify_one();
    if (m_thread.joinable())
    {
        m_thread.join();
    }
}

void PowerStateWorker::PostState(EXECUTION_STATE state)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pendingState = state;
    }
    m_cv.notify_one();
}

void PowerStateWorker::ThreadMain() noexcept
{
    EXECUTION_STATE lastApplied = 0;
    bool hasApplied = false;

    while (true)
    {
        EXECUTION_STATE desired = ES_CONTINUOUS;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this]() {
                return m_stop || m_pendingState.has_value();
            });
            if (m_stop)
            {
                break;
            }
            desired = *m_pendingState;
            m_pendingState.reset();
        }

        const EXECUTION_STATE previous = SetThreadExecutionState(desired);
        if (previous == 0)
        {
            try
            {
                Logger::warn(L"SetThreadExecutionState(0x{:X}) failed (error {}).", static_cast<unsigned int>(desired), GetLastError());
            }
            catch (...)
            {
            }
        }
        else if (!hasApplied || lastApplied != desired)
        {
            hasApplied = true;
            lastApplied = desired;
            try
            {
                Logger::info(L"Applied thread execution state 0x{:X}.", static_cast<unsigned int>(desired));
            }
            catch (...)
            {
            }
        }
    }

    // Always release system/display keep-awake requests before exiting this thread.
    SetThreadExecutionState(ES_CONTINUOUS);
}
