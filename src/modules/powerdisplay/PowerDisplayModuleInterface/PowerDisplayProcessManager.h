// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#include <common/utils/OnThreadExecutor.h>
#include <wil/resource.h>

#include <atomic>
#include <mutex>
#include <string>

/// <summary>
/// Manages the PowerToys.PowerDisplay.exe process and Named Pipe communication.
/// </summary>
class PowerDisplayProcessManager
{
public:
    PowerDisplayProcessManager();
    ~PowerDisplayProcessManager();
    PowerDisplayProcessManager(const PowerDisplayProcessManager&) = delete;
    PowerDisplayProcessManager& operator=(const PowerDisplayProcessManager&) = delete;

    /// <summary>
    /// Enable the module - starts the PowerToys.PowerDisplay.exe process.
    /// </summary>
    void start();

    /// <summary>
    /// Disable the module - gracefully stops and cleans up the PowerToys.PowerDisplay.exe process.
    /// </summary>
    void stop();

    /// <summary>
    /// Send a message to PowerToys.PowerDisplay.exe via Named Pipe.
    /// </summary>
    /// <param name="message_type">The message type (e.g., "Toggle", "ApplyProfile")</param>
    /// <param name="message_arg">Optional message argument</param>
    void send_message(const std::wstring& message_type, const std::wstring& message_arg = L"");

    /// <summary>
    /// Check if PowerToys.PowerDisplay.exe process is running.
    /// </summary>
    bool is_running() const noexcept;

private:
    bool is_process_running() const noexcept;
    void terminate_process() noexcept;
    void stop_process();
    HRESULT create_named_pipe_server(
        const std::wstring& pipe_name,
        wil::unique_hfile& pipe_handle,
        wil::unique_handle& connect_event,
        OVERLAPPED& overlapped,
        bool& already_connected,
        bool& pending_connect);
    HRESULT start_process(const std::wstring& pipe_name);
    HRESULT wait_for_pipe_client(
        wil::unique_hfile& pipe_handle,
        wil::unique_handle& connect_event,
        OVERLAPPED& overlapped,
        bool already_connected,
        bool& pending_connect);
    void refresh();
    bool send_named_pipe_message(const std::wstring& message_type, const std::wstring& message_arg = L"");

    std::atomic<bool> m_enabled = false;
    mutable std::mutex m_processMutex;
    wil::unique_handle m_hProcess;
    wil::unique_hfile m_write_pipe;
    wil::unique_handle m_cancelConnectEvent;
    // Destroy the worker before destroying the state accessed by its tasks.
    OnThreadExecutor m_thread_executor;
};
