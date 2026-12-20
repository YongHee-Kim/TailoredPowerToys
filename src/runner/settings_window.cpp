#include "pch.h"
#include <WinSafer.h>
#include <Sddl.h>
#include <shellapi.h>
#include <filesystem>
#include <sstream>
#include <aclapi.h>
#include <thread>

#include "powertoy_module.h"
#include <common/interop/two_way_pipe_message_ipc.h>
#include <common/interop/shared_constants.h>
#include "tray_icon.h"
#include "general_settings.h"
#include "restart_elevated.h"
#include "UpdateUtils.h"
#include "centralized_kb_hook.h"
#include "Generated files/resource.h"
#include "hotkey_conflict_detector.h"

#include <common/utils/json.h>
#include <common/SettingsAPI/settings_helpers.cpp>
#include <common/version/version.h>
#include <common/version/helper.h>
#include <common/logger/logger.h>
#include <common/utils/resources.h>
#include <common/utils/elevation.h>
#include <common/utils/process_path.h>
#include <common/utils/timeutil.h>
#include <common/utils/winapi_error.h>
#include <common/updating/updateState.h>
#include <common/themes/windows_colors.h>
#include "settings_window.h"
#include "settings_window_startup.h"
#include "settings_cli_request.h"
#include "bug_report.h"

#define BUFSIZE 1024

TwoWayPipeMessageIPC* current_settings_ipc = NULL;
std::mutex ipc_mutex;
std::atomic_bool isUpdateCheckThreadRunning = false;
std::atomic<DWORD> g_settings_process_id = 0;
HANDLE g_terminateSettingsEvent = CreateEventW(nullptr, false, false, CommonSharedConstants::TERMINATE_SETTINGS_SHARED_EVENT);

namespace
{
    json::JsonObject get_cli_settings_snapshot();
    SettingsWindowStartup settings_window_startup;

    using CliRequest = settings_cli::Request;

    wil::unique_event cli_stop_event;
    wil::unique_hfile cli_pipe;
    std::thread cli_thread;

    void apply_cli_request(PVOID data)
    {
        const std::unique_ptr<std::shared_ptr<CliRequest>> holder{ static_cast<std::shared_ptr<CliRequest>*>(data) };
        const auto& request = *holder;
        if (request->cancelled || GetTickCount64() >= request->deadline)
        {
            return;
        }
        settings_cli::complete_request(*request, [&] {
            const auto config = json::JsonObject::Parse(request->message);
            if (config.Size() != 1 || config.First().Current().Value().ValueType() != json::JsonValueType::Boolean)
            {
                throw std::runtime_error("Expected exactly one module name and a Boolean state.");
            }
            apply_module_status_update(config, true, true);
        }, [] {
            // The Settings UI also watches settings.json. Refresh its runtime snapshot
            // immediately when it already has a connection to the Runner.
            std::unique_lock lock{ ipc_mutex };
            if (current_settings_ipc)
            {
                current_settings_ipc->send(get_cli_settings_snapshot().Stringify().c_str());
            }
        });
    }

    bool wait_cli_io(HANDLE pipe, OVERLAPPED& operation, BOOL immediate, DWORD& transferred, DWORD timeout)
    {
        if (immediate)
        {
            return true;
        }
        if (GetLastError() != ERROR_IO_PENDING)
        {
            return false;
        }
        const HANDLE events[] = { cli_stop_event.get(), operation.hEvent };
        if (WaitForMultipleObjects(ARRAYSIZE(events), events, FALSE, timeout) == WAIT_OBJECT_0 + 1)
        {
            return GetOverlappedResult(pipe, &operation, &transferred, FALSE);
        }
        CancelIoEx(pipe, &operation);
        // The OVERLAPPED and its buffer must outlive cancellation completion.
        GetOverlappedResult(pipe, &operation, &transferred, TRUE);
        return false;
    }

    void serve_cli()
    try
    {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        auto uninitialize = wil::scope_exit([] { winrt::uninit_apartment(); });
        interop_auth::CallerPolicy policy;
        policy.enabled = true;
        policy.expectedDirectory = get_module_folderpath() + L"\\WinUI3Apps";
        policy.allowedBasenames = { L"PowerToys.Settings.Cli.exe" };
        policy.expectedVersion = interop_auth::GetOwnModuleVersion();
        interop_auth::VerificationCache cache;
        DWORD own_session = 0;
        THROW_IF_WIN32_BOOL_FALSE(ProcessIdToSessionId(GetCurrentProcessId(), &own_session));

        while (WaitForSingleObject(cli_stop_event.get(), 0) == WAIT_TIMEOUT)
        {
            wil::unique_event io_event{ CreateEventW(nullptr, TRUE, FALSE, nullptr) };
            THROW_LAST_ERROR_IF(!io_event);
            OVERLAPPED operation{};
            operation.hEvent = io_event.get();
            DWORD transferred = 0;
            const BOOL connected = settings_cli::connect_pipe(cli_pipe.get(), operation, cli_stop_event.get());
            if (!connected && GetLastError() != ERROR_PIPE_CONNECTED &&
                !wait_cli_io(cli_pipe.get(), operation, connected, transferred, INFINITE))
            {
                break;
            }

            auto disconnect = wil::scope_exit([] { DisconnectNamedPipe(cli_pipe.get()); });
            const auto identity = interop_auth::AuthenticateClient(cli_pipe.get(), policy, cache);
            DWORD client_session = MAXDWORD;
            if (!identity.accepted || !ProcessIdToSessionId(identity.pid, &client_session) || client_session != own_session)
            {
                continue;
            }

            wchar_t buffer[1024]{};
            ResetEvent(io_event.get());
            operation = {};
            operation.hEvent = io_event.get();
            if (!wait_cli_io(cli_pipe.get(), operation, ReadFile(cli_pipe.get(), buffer, sizeof(buffer), &transferred, &operation), transferred, 10000) ||
                transferred == 0 || transferred % sizeof(wchar_t) != 0)
            {
                continue;
            }

            const auto request = std::make_shared<CliRequest>();
            THROW_LAST_ERROR_IF(!request->completed);
            request->message.assign(buffer, transferred / sizeof(wchar_t));
            auto holder = std::make_unique<std::shared_ptr<CliRequest>>(request);
            if (!dispatch_run_on_main_ui_thread(apply_cli_request, holder.get()))
            {
                continue;
            }
            holder.release();
            const HANDLE events[] = { cli_stop_event.get(), request->completed.get() };
            if (WaitForMultipleObjects(ARRAYSIZE(events), events, FALSE, 10000) != WAIT_OBJECT_0 + 1)
            {
                request->cancelled = true;
                continue;
            }

            ResetEvent(io_event.get());
            operation = {};
            operation.hEvent = io_event.get();
            const auto& response = request->response;
            if (!wait_cli_io(cli_pipe.get(), operation, WriteFile(cli_pipe.get(), response.data(), static_cast<DWORD>(response.size() * sizeof(wchar_t)), &transferred, &operation), transferred, 10000))
            {
                continue;
            }
            // Wait for consumption before disconnecting (without an unbounded FlushFileBuffers).
            ResetEvent(io_event.get());
            operation = {};
            operation.hEvent = io_event.get();
            wait_cli_io(cli_pipe.get(), operation, ReadFile(cli_pipe.get(), buffer, sizeof(wchar_t), &transferred, &operation), transferred, 10000);
        }
    }
    catch (...)
    {
        Logger::error(L"Settings CLI server stopped unexpectedly; restart PowerToys to retry CLI module toggles.");
    }
}

void start_settings_cli_server()
try
{
    wil::unique_handle token;
    THROW_IF_WIN32_BOOL_FALSE(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, token.put()));
    DWORD size = 0;
    GetTokenInformation(token.get(), TokenGroups, nullptr, 0, &size);
    std::vector<BYTE> groups_buffer(size);
    THROW_IF_WIN32_BOOL_FALSE(GetTokenInformation(token.get(), TokenGroups, groups_buffer.data(), size, &size));
    const auto groups = reinterpret_cast<TOKEN_GROUPS*>(groups_buffer.data());
    std::wstring logon_sid;
    for (DWORD i = 0; i < groups->GroupCount; ++i)
    {
        if ((groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
        {
            wil::unique_hlocal_string sid;
            THROW_IF_WIN32_BOOL_FALSE(ConvertSidToStringSidW(groups->Groups[i].Sid, sid.put()));
            logon_sid = sid.get();
            break;
        }
    }
    THROW_HR_IF(E_ACCESSDENIED, logon_sid.empty());

    // Only this logon session can read/write data; clients cannot create pipe
    // instances or change the ACL. The medium label permits a non-elevated CLI.
    const auto sddl = std::wstring(is_process_elevated() ? L"O:BAG:BA" : L"") +
                      L"D:P(A;;GA;;;BA)(A;;0x12019b;;;" + logon_sid + L")S:(ML;;NW;;;ME)";
    wil::unique_hlocal_security_descriptor descriptor;
    THROW_IF_WIN32_BOOL_FALSE(ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, descriptor.put(), nullptr));
    SECURITY_ATTRIBUTES attributes{ sizeof(attributes), descriptor.get(), FALSE };
    const auto name = L"\\\\.\\pipe\\powertoys_settings_cli_" + std::to_wstring(GetCurrentProcessId());
    cli_stop_event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    THROW_LAST_ERROR_IF(!cli_stop_event);
    cli_pipe.reset(CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS, 1, 4096, 4096, 0, &attributes));
    THROW_LAST_ERROR_IF(!cli_pipe);
    cli_thread = std::thread(serve_cli);
}
catch (...)
{
    stop_settings_cli_server();
    Logger::error(L"Could not start the Settings CLI server; PowerToys will continue without CLI module toggles.");
}

void stop_settings_cli_server()
{
    SetEvent(cli_stop_event.get());
    if (cli_thread.joinable())
    {
        cli_thread.join();
    }
    cli_pipe.reset();
    cli_stop_event.reset();
}

json::JsonObject get_power_toys_settings()
{
    // Only loaded modules are reported. Settings does not read module configs from this response,
    // so loading deferred DLLs here would undo lazy loading for no consumer.
    // Main thread (Settings IPC is dispatched there), so reading modules() needs no lock.
    json::JsonObject result;
    for (const auto& [name, powertoy] : modules())
    {
        try
        {
            result.SetNamedValue(name, powertoy.json_config());
        }
        catch (...)
        {
            Logger::error(L"get_power_toys_settings(): got malformed json for {} module", name);
        }
    }
    return result;
}

json::JsonObject get_all_settings()
{
    json::JsonObject result;

    result.SetNamedValue(L"general", get_general_settings().to_json());
    result.SetNamedValue(L"powertoys", get_power_toys_settings());
    return result;
}

namespace
{
    json::JsonObject get_cli_settings_snapshot()
    {
        json::JsonObject result;
        result.SetNamedValue(L"cli_general", get_general_settings().to_json());
        return result;
    }
}

std::optional<std::wstring> dispatch_json_action_to_module(const json::JsonObject& powertoys_configs)
{
    std::optional<std::wstring> result;
    for (const auto& powertoy_element : powertoys_configs)
    {
        const std::wstring name{ powertoy_element.Key().c_str() };
        // Currently, there is only one custom action in the general settings screen,
        // so it has to be the "restart as (non-)elevated" button.
        if (name == L"general")
        {
            try
            {
                const auto value = powertoy_element.Value().GetObjectW();
                const auto action = value.GetNamedString(L"action_name");
                if (action == L"restart_elevation")
                {
                    if (is_process_elevated())
                    {
                        schedule_restart_as_non_elevated();
                        PostQuitMessage(0);
                    }
                    else
                    {
                        schedule_restart_as_elevated(true);
                        PostQuitMessage(0);
                    }
                }
                else if (action == L"restart_maintain_elevation")
                {
                    // this was added to restart and maintain elevation, which is needed after settings are change from outside the normal process.
                    // since a normal PostQuitMessage(0) would usually cause this process to save its in memory settings to disk, we need to
                    // send a PostQuitMessage(1) and check for that on exit, and skip the settings-flush.
                    auto loaded = PTSettingsHelper::load_general_settings();

                    if (is_process_elevated())
                    {
                        schedule_restart_as_elevated(true);
                        PostQuitMessage(1);
                    }
                    else
                    {
                        schedule_restart_as_non_elevated(true);
                        PostQuitMessage(1);
                    }
                }
                else if (action == L"check_for_updates")
                {
                    bool expected_isUpdateCheckThreadRunning = false;
                    if (isUpdateCheckThreadRunning.compare_exchange_strong(expected_isUpdateCheckThreadRunning, true))
                    {
                        std::thread([]() {
                            CheckForUpdatesCallback();
                            isUpdateCheckThreadRunning.store(false);
                        }).detach();
                    }
                }
                else if (action == L"request_update_state_date")
                {
                    json::JsonObject json;

                    auto update_state = UpdateState::read();
                    if (update_state.githubUpdateLastCheckedDate)
                    {
                        const time_t date = *update_state.githubUpdateLastCheckedDate;
                        json.SetNamedValue(L"updateStateDate", json::value(std::to_wstring(date)));
                    }

                    result.emplace(json.Stringify());
                }
            }
            catch (...)
            {
            }
        }
        else if (auto* powertoy = load_known_module(name))
        {
            const auto element = powertoy_element.Value().Stringify();
            (*powertoy)->call_custom_action(element.c_str());
        }
    }

    return result;
}

void send_json_config_to_module(const std::wstring& module_key, const std::wstring& settings, bool hotkeyUpdated)
{
    if (auto* powertoy = load_known_module(module_key))
    {
        (*powertoy)->set_config(settings.c_str());

        if (hotkeyUpdated)
        {
            powertoy->remove_hotkey_records();
            powertoy->update_hotkeys();
            powertoy->UpdateHotkeyEx();
        }
    }
}

void dispatch_json_config_to_modules(const json::JsonObject& powertoys_configs)
{
    for (const auto& powertoy_element : powertoys_configs)
    {
        const auto element = powertoy_element.Value().Stringify();

        /* As PowerToys Run hotkeys are not registered by the runner, hotkey updates are
         * triggered only when hotkey properties change to avoid incorrect conflict detection; 
         * otherwise, the existing logic remains.
         */
        auto settings = powertoy_element.Value().GetObjectW();
        bool hotkeyUpdated = true;
        if (settings.HasKey(L"properties"))
        {
            const auto properties = settings.GetNamedObject(L"properties");

            // Currently, only PowerToys Run settings use the 'hotkey_changed' property.
            if (properties.HasKey(L"hotkey_changed"))
            {
                json::get(properties, L"hotkey_changed", hotkeyUpdated, true);
            }
        }
        
        send_json_config_to_module(powertoy_element.Key().c_str(), element.c_str(), hotkeyUpdated);
    }
};

void dispatch_received_json(const std::wstring& json_to_parse)
{
    json::JsonObject j;
    const bool ok = json::JsonObject::TryParse(json_to_parse, j);
    if (!ok)
    {
        Logger::error(L"dispatch_received_json: got malformed json");
        return;
    }

    Logger::info(L"dispatch_received_json: received message");

    const auto acknowledge_settings = [&] {
        if (!json::has(j, L"settings_request_id", json::JsonValueType::String))
        {
            return;
        }
        json::JsonObject response;
        response.SetNamedValue(L"settings_applied", j.GetNamedValue(L"settings_request_id"));
        const std::wstring message{ response.Stringify() };
        // Each UI accepts only its own outstanding request IDs.
        {
            std::unique_lock lock{ ipc_mutex };
            if (current_settings_ipc)
                current_settings_ipc->send(message);
        }
    };

    for (const auto& base_element : j)
    {
        const auto name = base_element.Key();
        const auto value = base_element.Value();

        if (name == L"general")
        {
            apply_general_settings(value.GetObjectW());
            acknowledge_settings();
        }
        else if (name == L"module_status")
        {
            // Handle single module enable/disable update
            // Expected format: {"module_status": {"ModuleName": true/false}}
            apply_module_status_update(value.GetObjectW());
            acknowledge_settings();
        }
        else if (name == L"quick_access_sort_order")
        {
            auto general = get_general_settings().to_json();
            general.SetNamedValue(L"dashboard_sort_order", value);
            apply_general_settings(general);
            acknowledge_settings();
        }
        else if (name == L"powertoys")
        {
            dispatch_json_config_to_modules(value.GetObjectW());
            const std::wstring settings_string{ get_all_settings().Stringify().c_str() };
            {
                std::unique_lock lock{ ipc_mutex };
                if (current_settings_ipc)
                    current_settings_ipc->send(settings_string);
            }
        }
        else if (name == L"refresh")
        {
            const std::wstring settings_string{ get_all_settings().Stringify().c_str() };
            {
                std::unique_lock lock{ ipc_mutex };
                if (current_settings_ipc)
                    current_settings_ipc->send(settings_string);
            }
        }
        else if (name == L"action")
        {
            auto result = dispatch_json_action_to_module(value.GetObjectW());
            if (result.has_value())
            {
                {
                    std::unique_lock lock{ ipc_mutex };
                    if (current_settings_ipc)
                        current_settings_ipc->send(result.value());
                }
            }
        }
        else if (name == L"bugreport")
        {
            launch_bug_report();
        }
        else if (name == L"bug_report_status")
        {
            json::JsonObject result;
            result.SetNamedValue(L"bug_report_running", winrt::Windows::Data::Json::JsonValue::CreateBooleanValue(is_bug_report_running()));
            std::unique_lock lock{ ipc_mutex };
            if (current_settings_ipc)
                current_settings_ipc->send(result.Stringify().c_str());
        }
        else if (name == L"killrunner")
        {
            const auto pt_main_window = FindWindowW(pt_tray_icon_window_class, nullptr);
            if (pt_main_window != nullptr)
            {
                SendMessageW(pt_main_window, WM_CLOSE, 0, 0);
            }
        }
        else if (name == L"language")
        {
            constexpr const wchar_t* language_filename = L"\\language.json";
            const std::wstring save_file_location = PTSettingsHelper::get_root_save_folder_location() + language_filename;
            json::to_file(save_file_location, j);
        }
        else if (name == L"check_hotkey_conflict")
        {
            try
            {
                PowertoyModuleIface::Hotkey hotkey;
                hotkey.win = value.GetObjectW().GetNamedBoolean(L"win", false);
                hotkey.ctrl = value.GetObjectW().GetNamedBoolean(L"ctrl", false);
                hotkey.shift = value.GetObjectW().GetNamedBoolean(L"shift", false);
                hotkey.alt = value.GetObjectW().GetNamedBoolean(L"alt", false);
                hotkey.key = static_cast<unsigned char>(value.GetObjectW().GetNamedNumber(L"key", 0));

                std::wstring requestId = value.GetObjectW().GetNamedString(L"request_id", L"").c_str();

                auto& hkmng = HotkeyConflictDetector::HotkeyConflictManager::GetInstance();
                bool hasConflict = hkmng.HasConflict(hotkey);

                json::JsonObject response;
                response.SetNamedValue(L"response_type", json::JsonValue::CreateStringValue(L"hotkey_conflict_result"));
                response.SetNamedValue(L"request_id", json::JsonValue::CreateStringValue(requestId));
                response.SetNamedValue(L"has_conflict", json::JsonValue::CreateBooleanValue(hasConflict));

                if (hasConflict)
                {
                    auto conflicts = hkmng.GetAllConflicts(hotkey);
                    if (!conflicts.empty())
                    {
                        // Include all conflicts in the response
                        json::JsonArray allConflicts;
                        for (const auto& conflict : conflicts)
                        {
                            json::JsonObject conflictObj;
                            conflictObj.SetNamedValue(L"module", json::JsonValue::CreateStringValue(conflict.moduleName));
                            conflictObj.SetNamedValue(L"hotkeyID", json::JsonValue::CreateNumberValue(conflict.hotkeyID));
                            allConflicts.Append(conflictObj);
                        }
                        response.SetNamedValue(L"all_conflicts", allConflicts);
                    }
                }

                std::unique_lock lock{ ipc_mutex };
                if (current_settings_ipc)
                {
                    current_settings_ipc->send(response.Stringify().c_str());
                }
            }
            catch (...)
            {
                Logger::error(L"Failed to process hotkey conflict check request");
            }
        }
        else if (name == L"get_all_hotkey_conflicts")
        {
            try
            {
                auto& hkmng = HotkeyConflictDetector::HotkeyConflictManager::GetInstance();
                auto conflictsJson = hkmng.GetHotkeyConflictsAsJson();

                // Add response type identifier
                conflictsJson.SetNamedValue(L"response_type", json::JsonValue::CreateStringValue(L"all_hotkey_conflicts"));

                std::unique_lock lock{ ipc_mutex };
                if (current_settings_ipc)
                {
                    current_settings_ipc->send(conflictsJson.Stringify().c_str());
                }
            }
            catch (...)
            {
                Logger::error(L"Failed to process get all hotkey conflicts request");
            }
        }
    }
    return;
}

void dispatch_received_json_callback(PVOID data)
{
    const std::unique_ptr<std::wstring> msg{ static_cast<std::wstring*>(data) };
    dispatch_received_json(*msg);
}

void receive_json_send_to_main_thread(const std::wstring& msg)
{
    auto copy = std::make_unique<std::wstring>(msg);
    if (dispatch_run_on_main_ui_thread(dispatch_received_json_callback, copy.get()))
    {
        copy.release();
    }
}

namespace
{
    constexpr const wchar_t* settings_window_class = L"PowerToys_ImGui_SettingsWindow";

    std::wstring ensure_settings_json_file_exists()
    {
        const auto path = PTSettingsHelper::get_powertoys_general_save_file_location();
        std::error_code ec;
        const bool exists = std::filesystem::exists(path, ec);
        if (ec)
        {
            Logger::warn("ensure_settings_json_file_exists: Failed to check if settings.json exists: {}", ec.message());
        }
        else if (!exists)
        {
            const auto parent = std::filesystem::path(path).parent_path();
            if (!parent.empty())
            {
                std::filesystem::create_directories(parent, ec);
                if (ec)
                {
                    Logger::warn("ensure_settings_json_file_exists: Failed to create settings directory: {}", ec.message());
                }
            }
            auto settings = get_general_settings();
            if (settings.isDataLoadedSuccessfully)
            {
                mark_general_settings_self_write();
                auto mark_after = wil::scope_exit([] { mark_general_settings_self_write(); });
                PTSettingsHelper::save_general_settings(settings.to_json());
            }
            else
            {
                Logger::warn(L"ensure_settings_json_file_exists: Skipping initial settings.json creation because settings failed to load.");
            }
        }
        return path;
    }
}

void open_settings_json_file()
{
    const auto path = ensure_settings_json_file_exists();
    const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    if (result <= 32)
    {
        Logger::warn(L"open_settings_json_file: ShellExecuteW failed for {} with code {}", path, result);
    }
}

void open_settings_window(std::optional<std::wstring> settings_window)
{
    if (settings_window_startup.DeferOrCancel(settings_window))
    {
        return;
    }

    ensure_settings_json_file_exists();

    if (const HWND existing = FindWindowW(settings_window_class, nullptr))
    {
        if (IsIconic(existing))
        {
            ShowWindow(existing, SW_RESTORE);
        }
        SetForegroundWindow(existing);
        return;
    }

    const std::wstring moduleFolder = get_module_folderpath();
    const std::wstring exePath = moduleFolder + L"\\PowerToys.Settings.exe";
    std::error_code ec;
    const bool exeExists = std::filesystem::exists(exePath, ec) && !ec && !std::filesystem::is_directory(exePath, ec);
    if (ec)
    {
        Logger::warn("open_settings_window: Failed to check PowerToys.Settings.exe existence: {}", ec.message());
    }

    if (!exeExists)
    {
        Logger::info(L"open_settings_window: {} not found; falling back to settings.json", exePath);
        open_settings_json_file();
        return;
    }

    bool create_failed = false;
    DWORD create_error = ERROR_SUCCESS;
    settings_window_startup.TryLaunch([&] {
        if (g_terminateSettingsEvent)
        {
            ResetEvent(g_terminateSettingsEvent);
        }

        std::wstring cmdLine = L"\"" + exePath + L"\" --pid " + std::to_wstring(GetCurrentProcessId());
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exePath.c_str(),
                            cmdLine.data(),
                            nullptr,
                            nullptr,
                            FALSE,
                            0,
                            nullptr,
                            moduleFolder.c_str(),
                            &si,
                            &pi))
        {
            create_failed = true;
            create_error = GetLastError();
            return false;
        }

        g_settings_process_id = pi.dwProcessId;
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    });

    if (create_failed)
    {
        Logger::error(L"open_settings_window: CreateProcessW failed for {} with error {}", exePath, create_error);
        open_settings_json_file();
    }
}

SettingsWindowStartup::Completion complete_settings_window_startup(bool openSettings, std::optional<std::wstring> settings_window)
{
    return settings_window_startup.CompleteStartup(openSettings, std::move(settings_window));
}

void cancel_settings_window_startup()
{
    settings_window_startup.Stop();
}

void close_settings_window()
{
    const DWORD settings_pid = g_settings_process_id.exchange(0);
    if (settings_pid == 0)
    {
        return;
    }

    if (g_terminateSettingsEvent)
    {
        SetEvent(g_terminateSettingsEvent);
    }

    wil::unique_handle proc{ OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, settings_pid) };
    if (proc)
    {
        const DWORD wait_result = WaitForSingleObject(proc.get(), 1500);
        if (wait_result == WAIT_TIMEOUT)
        {
            Logger::warn(L"close_settings_window: Settings process {} did not exit within 1500 ms; terminating.", settings_pid);
            TerminateProcess(proc.get(), 0);
        }
        else if (wait_result == WAIT_FAILED)
        {
            Logger::warn(L"close_settings_window: WaitForSingleObject failed for Settings process {} with error {}", settings_pid, GetLastError());
        }
    }

    if (g_terminateSettingsEvent)
    {
        ResetEvent(g_terminateSettingsEvent);
    }
}

bool open_oobe_window()
{
    return false;
}

void open_scoobe_window()
{
}

std::string ESettingsWindowNames_to_string(ESettingsWindowNames value)
{
    switch (value)
    {
    case ESettingsWindowNames::Dashboard:
        return "Dashboard";
    case ESettingsWindowNames::Overview:
        return "Overview";
    case ESettingsWindowNames::AlwaysOnTop:
        return "AlwaysOnTop";
    case ESettingsWindowNames::Awake:
        return "Awake";
    case ESettingsWindowNames::ColorPicker:
        return "ColorPicker";
    case ESettingsWindowNames::CmdNotFound:
        return "CmdNotFound";
    case ESettingsWindowNames::LightSwitch:
        return "LightSwitch";
    case ESettingsWindowNames::FancyZones:
        return "FancyZones";
    case ESettingsWindowNames::FileLocksmith:
        return "FileLocksmith";
    case ESettingsWindowNames::Run:
        return "Run";
    case ESettingsWindowNames::ImageResizer:
        return "ImageResizer";
    case ESettingsWindowNames::KBM:
        return "KBM";
    case ESettingsWindowNames::MouseUtils:
        return "MouseUtils";
    case ESettingsWindowNames::MouseWithoutBorders:
        return "MouseWithoutBorders";
    case ESettingsWindowNames::Peek:
        return "Peek";
    case ESettingsWindowNames::PowerAccent:
        return "PowerAccent";
    case ESettingsWindowNames::PowerLauncher:
        return "PowerLauncher";
    case ESettingsWindowNames::PowerPreview:
        return "PowerPreview";
    case ESettingsWindowNames::PowerRename:
        return "PowerRename";
    case ESettingsWindowNames::FileExplorer:
        return "FileExplorer";
    case ESettingsWindowNames::ShortcutGuide:
        return "ShortcutGuide";
    case ESettingsWindowNames::Hosts:
        return "Hosts";
    case ESettingsWindowNames::MeasureTool:
        return "MeasureTool";
    case ESettingsWindowNames::PowerOCR:
        return "PowerOcr";
    case ESettingsWindowNames::Workspaces:
        return "Workspaces";
    case ESettingsWindowNames::RegistryPreview:
        return "RegistryPreview";
    case ESettingsWindowNames::CropAndLock:
        return "CropAndLock";
    case ESettingsWindowNames::EnvironmentVariables:
        return "EnvironmentVariables";
    case ESettingsWindowNames::AdvancedPaste:
        return "AdvancedPaste";
    case ESettingsWindowNames::NewPlus:
        return "NewPlus";
    case ESettingsWindowNames::CmdPal:
        return "CmdPal";
    case ESettingsWindowNames::ZoomIt:
        return "ZoomIt";
    case ESettingsWindowNames::PowerDisplay:
        return "PowerDisplay";
    case ESettingsWindowNames::GrabAndMove:
        return "GrabAndMove";
    case ESettingsWindowNames::DisplayToggle:
        return "DisplayToggle";
    default:
    {
        Logger::error(L"Can't convert ESettingsWindowNames value={} to string", static_cast<int>(value));
        assert(false);
    }
    }
    return "";
}

ESettingsWindowNames ESettingsWindowNames_from_string(std::string value)
{
    if (value == "Dashboard")
    {
        return ESettingsWindowNames::Dashboard;
    }
    else if (value == "Overview")
    {
        return ESettingsWindowNames::Overview;
    }
    else if (value == "AlwaysOnTop")
    {
        return ESettingsWindowNames::AlwaysOnTop;
    }
    else if (value == "Awake")
    {
        return ESettingsWindowNames::Awake;
    }
    else if (value == "ColorPicker")
    {
        return ESettingsWindowNames::ColorPicker;
    }
    else if (value == "CmdNotFound")
    {
        return ESettingsWindowNames::CmdNotFound;
    }
    else if (value == "LightSwitch")
    {
        return ESettingsWindowNames::LightSwitch;
    }
    else if (value == "FancyZones")
    {
        return ESettingsWindowNames::FancyZones;
    }
    else if (value == "FileLocksmith")
    {
        return ESettingsWindowNames::FileLocksmith;
    }
    else if (value == "Run")
    {
        return ESettingsWindowNames::Run;
    }
    else if (value == "ImageResizer")
    {
        return ESettingsWindowNames::ImageResizer;
    }
    else if (value == "KBM")
    {
        return ESettingsWindowNames::KBM;
    }
    else if (value == "MouseUtils")
    {
        return ESettingsWindowNames::MouseUtils;
    }
    else if (value == "MouseWithoutBorders")
    {
        return ESettingsWindowNames::MouseWithoutBorders;
    }
    else if (value == "Peek")
    {
        return ESettingsWindowNames::Peek;
    }
    else if (value == "PowerAccent")
    {
        return ESettingsWindowNames::PowerAccent;
    }
    else if (value == "PowerLauncher")
    {
        return ESettingsWindowNames::PowerLauncher;
    }
    else if (value == "PowerPreview")
    {
        return ESettingsWindowNames::PowerPreview;
    }
    else if (value == "PowerRename")
    {
        return ESettingsWindowNames::PowerRename;
    }
    else if (value == "FileExplorer")
    {
        return ESettingsWindowNames::FileExplorer;
    }
    else if (value == "ShortcutGuide")
    {
        return ESettingsWindowNames::ShortcutGuide;
    }
    else if (value == "Hosts")
    {
        return ESettingsWindowNames::Hosts;
    }
    else if (value == "MeasureTool")
    {
        return ESettingsWindowNames::MeasureTool;
    }
    else if (value == "PowerOcr")
    {
        return ESettingsWindowNames::PowerOCR;
    }
    else if (value == "Workspaces")
    {
        return ESettingsWindowNames::Workspaces;
    }
    else if (value == "RegistryPreview")
    {
        return ESettingsWindowNames::RegistryPreview;
    }
    else if (value == "CropAndLock")
    {
        return ESettingsWindowNames::CropAndLock;
    }
    else if (value == "EnvironmentVariables")
    {
        return ESettingsWindowNames::EnvironmentVariables;
    }
    else if (value == "AdvancedPaste")
    {
        return ESettingsWindowNames::AdvancedPaste;
    }
    else if (value == "NewPlus")
    {
        return ESettingsWindowNames::NewPlus;
    }
    else if (value == "CmdPal")
    {
        return ESettingsWindowNames::CmdPal;
    }
    else if (value == "ZoomIt")
    {
        return ESettingsWindowNames::ZoomIt;
    }
    else if (value == "PowerDisplay")
    {
        return ESettingsWindowNames::PowerDisplay;
    }
    else if (value == "GrabAndMove")
    {
        return ESettingsWindowNames::GrabAndMove;
    }
    else if (value == "DisplayToggle")
    {
        return ESettingsWindowNames::DisplayToggle;
    }
    else
    {
        Logger::error(L"Can't convert string value={} to ESettingsWindowNames", winrt::to_hstring(value));
        assert(false);
    }

    return ESettingsWindowNames::Dashboard;
}
