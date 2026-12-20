// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "pch.h"
#include "PowerDisplayProcessManager.h"

#include <common/interop/shared_constants.h>
#include <common/logger/logger.h>
#include <common/utils/process_path.h>
#include <common/utils/winapi_error.h>
#include <rpc.h>

#include <array>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace
{
    constexpr DWORD kPipeBufferSize = 16384;
    constexpr DWORD kPipeConnectTimeoutMs = 10000;
    constexpr DWORD kPipeWriteTimeoutMs = 2000;
    constexpr DWORD kGracefulExitTimeoutMs = 3000;
    constexpr DWORD kPostTerminateWaitMs = 1000;
    constexpr wchar_t kPipeNamePrefix[] = L"powertoys_power_display_";
    constexpr wchar_t kExecutableName[] = L"PowerToys.PowerDisplay.exe";

    std::optional<std::wstring> get_pipe_name(const std::wstring& prefix)
    {
        UUID temp_uuid{};
        const RPC_STATUS createStatus = UuidCreate(&temp_uuid);
        if (createStatus != RPC_S_OK && createStatus != RPC_S_UUID_LOCAL_ONLY)
        {
            Logger::error(L"UuidCreate failed with RPC status {}", createStatus);
            return std::nullopt;
        }

        RPC_WSTR uuid_chars = nullptr;
        const RPC_STATUS stringStatus = UuidToStringW(&temp_uuid, &uuid_chars);
        if (stringStatus != RPC_S_OK || !uuid_chars)
        {
            Logger::error(L"UuidToStringW failed with RPC status {}", stringStatus);
            return std::nullopt;
        }

        const auto freeUuid = wil::scope_exit([&uuid_chars]() noexcept {
            RpcStringFreeW(&uuid_chars);
        });

        return std::format(L"{}{}", prefix, reinterpret_cast<const wchar_t*>(uuid_chars));
    }

    std::wstring get_module_directory()
    {
        SetLastError(ERROR_SUCCESS);
        return get_module_folderpath(reinterpret_cast<HMODULE>(&__ImageBase));
    }

    void cancel_pending_io(HANDLE handle, OVERLAPPED& overlapped) noexcept
    {
        if (handle == nullptr || handle == INVALID_HANDLE_VALUE)
        {
            return;
        }

        CancelIoEx(handle, &overlapped);
        DWORD transferred = 0;
        GetOverlappedResult(handle, &overlapped, &transferred, TRUE);
    }
}

PowerDisplayProcessManager::PowerDisplayProcessManager() :
    m_cancelConnectEvent{ CreateEventW(nullptr, TRUE, FALSE, nullptr) }
{
    if (!m_cancelConnectEvent)
    {
        Logger::warn(L"Failed to create PowerDisplay pipe cancel event: {}", get_last_error_or_default(GetLastError()));
    }
}

PowerDisplayProcessManager::~PowerDisplayProcessManager()
{
    try
    {
        stop();
    }
    catch (...)
    {
        // Destructor must not throw.
    }
}

void PowerDisplayProcessManager::start()
{
    {
        std::lock_guard lock{ m_processMutex };
        m_enabled = true;
        if (m_cancelConnectEvent)
        {
            ResetEvent(m_cancelConnectEvent.get());
        }
        m_thread_executor.submit(OnThreadExecutor::task_t{ [this]() { refresh(); } });
    }
}

void PowerDisplayProcessManager::stop()
{
    std::future<void> future;
    {
        std::lock_guard lock{ m_processMutex };
        m_enabled = false;
        if (m_cancelConnectEvent)
        {
            SetEvent(m_cancelConnectEvent.get());
        }
        future = m_thread_executor.submit(OnThreadExecutor::task_t{ [this]() { refresh(); } });
    }

    future.wait();
}

void PowerDisplayProcessManager::send_message(const std::wstring& message_type, const std::wstring& message_arg)
{
    m_thread_executor.submit(OnThreadExecutor::task_t{ [this, message_type, message_arg]() {
        if (!m_enabled)
        {
            Logger::warn(L"Ignoring '{}' message because PowerDisplay is disabled", message_type);
            return;
        }

        // If the process exited or pipe broke while enabled, restart before delivering the message.
        if (!is_process_running() || !m_write_pipe.is_valid())
        {
            refresh();

            if (!is_process_running() || !m_write_pipe.is_valid())
            {
                Logger::warn(L"PowerDisplay process is not connected; '{}' message was not delivered", message_type);
                return;
            }
        }

        if (!send_named_pipe_message(message_type, message_arg))
        {
            Logger::warn(L"Failed to send '{}' message to PowerDisplay over named pipe", message_type);
        }
    } });
}

bool PowerDisplayProcessManager::is_running() const noexcept
{
    return is_process_running();
}

bool PowerDisplayProcessManager::is_process_running() const noexcept
{
    std::lock_guard lock{ m_processMutex };
    return m_hProcess && m_hProcess.get() != INVALID_HANDLE_VALUE &&
           WaitForSingleObject(m_hProcess.get(), 0) == WAIT_TIMEOUT;
}

void PowerDisplayProcessManager::terminate_process() noexcept
{
    HANDLE rawProcess = nullptr;
    {
        std::lock_guard lock{ m_processMutex };
        rawProcess = m_hProcess.get();
    }

    if (rawProcess && rawProcess != INVALID_HANDLE_VALUE)
    {
        if (WaitForSingleObject(rawProcess, 0) == WAIT_TIMEOUT)
        {
            TerminateProcess(rawProcess, 1);
            WaitForSingleObject(rawProcess, kPostTerminateWaitMs);
        }
    }

    m_write_pipe.reset();
    {
        std::lock_guard lock{ m_processMutex };
        m_hProcess.reset();
    }
}

void PowerDisplayProcessManager::stop_process()
{
    if (m_write_pipe.is_valid())
    {
        send_named_pipe_message(CommonSharedConstants::POWER_DISPLAY_TERMINATE_APP_MESSAGE);
    }

    HANDLE rawProcess = nullptr;
    {
        std::lock_guard lock{ m_processMutex };
        rawProcess = m_hProcess.get();
    }

    if (rawProcess && rawProcess != INVALID_HANDLE_VALUE)
    {
        const DWORD waitResult = WaitForSingleObject(rawProcess, kGracefulExitTimeoutMs);
        if (waitResult == WAIT_TIMEOUT)
        {
            Logger::warn(L"PowerDisplay process failed to exit within {} ms; terminating", kGracefulExitTimeoutMs);
            TerminateProcess(rawProcess, 1);
            WaitForSingleObject(rawProcess, kPostTerminateWaitMs);
        }
        else if (waitResult == WAIT_OBJECT_0)
        {
            Logger::trace(L"PowerDisplay process successfully exited");
        }
        else
        {
            Logger::warn(L"WaitForSingleObject failed while stopping PowerDisplay process (result={})", waitResult);
        }
    }

    m_write_pipe.reset();
    {
        std::lock_guard lock{ m_processMutex };
        m_hProcess.reset();
    }
}

HRESULT PowerDisplayProcessManager::create_named_pipe_server(
    const std::wstring& pipe_name,
    wil::unique_hfile& pipe_handle,
    wil::unique_handle& connect_event,
    OVERLAPPED& overlapped,
    bool& already_connected,
    bool& pending_connect)
{
    already_connected = false;
    pending_connect = false;
    pipe_handle.reset();
    connect_event.reset();
    overlapped = {};

    const std::wstring full_pipe_name = std::format(L"\\\\.\\pipe\\{}", pipe_name);

    const HANDLE rawPipe = CreateNamedPipeW(
        full_pipe_name.c_str(),
        PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
        1,
        kPipeBufferSize,
        0,
        0,
        nullptr);

    if (rawPipe == nullptr || rawPipe == INVALID_HANDLE_VALUE)
    {
        Logger::error(L"Error creating named pipe '{}': {}", full_pipe_name, get_last_error_or_default(GetLastError()));
        return E_FAIL;
    }

    pipe_handle.reset(rawPipe);

    connect_event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!connect_event)
    {
        Logger::error(L"Error creating overlapped connect event for named pipe: {}", get_last_error_or_default(GetLastError()));
        pipe_handle.reset();
        return E_FAIL;
    }

    overlapped.hEvent = connect_event.get();

    if (ConnectNamedPipe(pipe_handle.get(), &overlapped))
    {
        already_connected = true;
        return S_OK;
    }

    const DWORD lastError = GetLastError();
    if (lastError == ERROR_PIPE_CONNECTED)
    {
        already_connected = true;
        return S_OK;
    }

    if (lastError == ERROR_IO_PENDING)
    {
        pending_connect = true;
        return S_OK;
    }

    Logger::error(L"Error starting ConnectNamedPipe on '{}': {}", full_pipe_name, get_last_error_or_default(lastError));
    connect_event.reset();
    pipe_handle.reset();
    return E_FAIL;
}

HRESULT PowerDisplayProcessManager::start_process(const std::wstring& pipe_name)
{
    const std::wstring moduleFolder = get_module_directory();
    if (moduleFolder.empty())
    {
        Logger::error(L"Failed to resolve PowerDisplay module folder");
        return E_FAIL;
    }

    const std::wstring exePath = (std::filesystem::path(moduleFolder) / kExecutableName).wstring();
    const DWORD powertoysPid = GetCurrentProcessId();
    std::wstring commandLine = std::format(L"\"{}\" {} {}", exePath, powertoysPid, pipe_name);

    STARTUPINFOW startupInfo{};
    startupInfo.cb = sizeof(startupInfo);
    startupInfo.dwFlags = STARTF_USESHOWWINDOW;
    startupInfo.wShowWindow = SW_SHOWNORMAL;

    PROCESS_INFORMATION processInfo{};

    const BOOL started = CreateProcessW(
        exePath.c_str(),
        commandLine.data(),
        nullptr,
        nullptr,
        FALSE,
        0,
        nullptr,
        moduleFolder.c_str(),
        &startupInfo,
        &processInfo);

    if (!started)
    {
        Logger::error(L"PowerDisplay process '{}' failed to start: {}", exePath, get_last_error_or_default(GetLastError()));
        return E_FAIL;
    }

    if (processInfo.hThread != nullptr)
    {
        CloseHandle(processInfo.hThread);
    }

    {
        std::lock_guard lock{ m_processMutex };
        m_hProcess.reset(processInfo.hProcess);
    }

    Logger::trace(L"Successfully started PowerDisplay process (pid={})", processInfo.dwProcessId);
    return S_OK;
}

HRESULT PowerDisplayProcessManager::wait_for_pipe_client(
    wil::unique_hfile& pipe_handle,
    wil::unique_handle& connect_event,
    OVERLAPPED& overlapped,
    bool already_connected,
    bool& pending_connect)
{
    if (already_connected)
    {
        m_write_pipe = std::move(pipe_handle);
        Logger::trace(L"PowerDisplay connected to named pipe");
        return S_OK;
    }

    if (!pipe_handle.is_valid() || !connect_event)
    {
        return E_FAIL;
    }

    std::array<HANDLE, 3> waitHandles{};
    DWORD handleCount = 0;
    const DWORD connectIndex = handleCount++;
    waitHandles[connectIndex] = connect_event.get();

    DWORD processIndex = WAIT_FAILED;
    HANDLE rawProcess = nullptr;
    {
        std::lock_guard lock{ m_processMutex };
        rawProcess = m_hProcess.get();
    }
    if (rawProcess && rawProcess != INVALID_HANDLE_VALUE)
    {
        processIndex = handleCount++;
        waitHandles[processIndex] = rawProcess;
    }

    DWORD cancelIndex = WAIT_FAILED;
    if (m_cancelConnectEvent)
    {
        cancelIndex = handleCount++;
        waitHandles[cancelIndex] = m_cancelConnectEvent.get();
    }

    const DWORD waitResult = WaitForMultipleObjects(handleCount, waitHandles.data(), FALSE, kPipeConnectTimeoutMs);
    if (waitResult == WAIT_OBJECT_0 + connectIndex)
    {
        DWORD bytesTransferred = 0;
        if (GetOverlappedResult(pipe_handle.get(), &overlapped, &bytesTransferred, FALSE))
        {
            pending_connect = false;
            m_write_pipe = std::move(pipe_handle);
            Logger::trace(L"PowerDisplay successfully connected to named pipe");
            return S_OK;
        }

        const DWORD resultError = GetLastError();
        Logger::error(L"GetOverlappedResult failed waiting for PowerDisplay pipe connection: {}", get_last_error_or_default(resultError));
        pending_connect = false;
        return E_FAIL;
    }

    if (processIndex != WAIT_FAILED && waitResult == WAIT_OBJECT_0 + processIndex)
    {
        Logger::error(L"PowerDisplay process exited before connecting to named pipe");
    }
    else if (cancelIndex != WAIT_FAILED && waitResult == WAIT_OBJECT_0 + cancelIndex)
    {
        Logger::trace(L"Cancelled waiting for PowerDisplay named pipe connection");
        cancel_pending_io(pipe_handle.get(), overlapped);
        pending_connect = false;
        return E_ABORT;
    }
    else if (waitResult == WAIT_TIMEOUT)
    {
        Logger::error(L"Timed out after {} ms waiting for PowerDisplay to connect to named pipe", kPipeConnectTimeoutMs);
    }
    else
    {
        Logger::error(L"WaitForMultipleObjects failed waiting for PowerDisplay pipe connection: {} ({})", waitResult, get_last_error_or_default(GetLastError()));
    }

    cancel_pending_io(pipe_handle.get(), overlapped);
    pending_connect = false;
    return E_FAIL;
}

void PowerDisplayProcessManager::refresh()
{
    if (!m_enabled)
    {
        Logger::trace(L"Exiting PowerDisplay process");
        stop_process();
        return;
    }

    if (is_process_running() && m_write_pipe.is_valid())
    {
        return;
    }

    // Ensure any previous process/pipe state is cleaned up before starting fresh.
    stop_process();

    if (!m_enabled)
    {
        return;
    }

    Logger::trace(L"Starting PowerDisplay process");

    const auto pipeName = get_pipe_name(kPipeNamePrefix);
    if (!pipeName)
    {
        return;
    }

    wil::unique_hfile pipeHandle;
    wil::unique_handle connectEvent;
    OVERLAPPED overlapped{};
    bool alreadyConnected = false;
    bool pendingConnect = false;

    const auto cancelOnExit = wil::scope_exit([&]() noexcept {
        if (pendingConnect && pipeHandle.is_valid())
        {
            cancel_pending_io(pipeHandle.get(), overlapped);
            pendingConnect = false;
        }
    });

    // Step 1: Create the named pipe and begin overlapped ConnectNamedPipe BEFORE launching the executable.
    if (FAILED(create_named_pipe_server(*pipeName, pipeHandle, connectEvent, overlapped, alreadyConnected, pendingConnect)))
    {
        return;
    }

    if (!m_enabled)
    {
        return;
    }

    // Step 2: Launch PowerToys.PowerDisplay.exe directly from moduleFolder.
    if (FAILED(start_process(*pipeName)))
    {
        return;
    }

    // Step 3: Wait for the client to connect over the overlapped pipe.
    if (FAILED(wait_for_pipe_client(pipeHandle, connectEvent, overlapped, alreadyConnected, pendingConnect)))
    {
        Logger::error(L"Named pipe connection failed; terminating PowerDisplay process");
        terminate_process();
    }
}

bool PowerDisplayProcessManager::send_named_pipe_message(const std::wstring& message_type, const std::wstring& message_arg)
{
    if (!m_write_pipe.is_valid())
    {
        return false;
    }

    const std::wstring message = message_arg.empty()
        ? std::format(L"{}\r\n", message_type)
        : std::format(L"{} {}\r\n", message_type, message_arg);

    const size_t byteCountSizeT = message.size() * sizeof(wchar_t);
    if (byteCountSizeT == 0 || byteCountSizeT > (std::numeric_limits<DWORD>::max)())
    {
        Logger::error(L"Invalid PowerDisplay pipe message size {} for '{}'", byteCountSizeT, message_type);
        return false;
    }

    const DWORD bytesToWrite = static_cast<DWORD>(byteCountSizeT);

    wil::unique_handle writeEvent{ CreateEventW(nullptr, TRUE, FALSE, nullptr) };
    if (!writeEvent)
    {
        Logger::error(L"Failed to create overlapped write event for PowerDisplay pipe: {}", get_last_error_or_default(GetLastError()));
        return false;
    }

    OVERLAPPED overlapped{};
    overlapped.hEvent = writeEvent.get();

    DWORD bytesWritten = 0;
    if (WriteFile(m_write_pipe.get(), message.data(), bytesToWrite, &bytesWritten, &overlapped))
    {
        return bytesWritten == bytesToWrite;
    }

    const DWORD lastError = GetLastError();
    if (lastError != ERROR_IO_PENDING)
    {
        Logger::warn(L"WriteFile failed on PowerDisplay pipe for '{}': {}", message_type, get_last_error_or_default(lastError));
        m_write_pipe.reset();
        return false;
    }

    const DWORD waitResult = WaitForSingleObject(writeEvent.get(), kPipeWriteTimeoutMs);
    if (waitResult == WAIT_OBJECT_0)
    {
        if (GetOverlappedResult(m_write_pipe.get(), &overlapped, &bytesWritten, FALSE) && bytesWritten == bytesToWrite)
        {
            return true;
        }

        const DWORD resultError = GetLastError();
        Logger::warn(L"GetOverlappedResult failed on PowerDisplay pipe write for '{}': {}", message_type, get_last_error_or_default(resultError));
        m_write_pipe.reset();
        return false;
    }

    Logger::warn(L"Timed out or failed waiting for PowerDisplay pipe write for '{}' (result={})", message_type, waitResult);
    cancel_pending_io(m_write_pipe.get(), overlapped);
    m_write_pipe.reset();
    return false;
}
