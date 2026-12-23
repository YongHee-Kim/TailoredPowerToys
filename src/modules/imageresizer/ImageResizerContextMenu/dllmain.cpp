#include "pch.h"

#include <algorithm>
#include <limits>
#include <shobjidl_core.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <string>
#include <thread>
#include <vector>
#include <rpc.h>

#include <wil/resource.h>
#include <wil/win32_helpers.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <wrl/module.h>

#include "resource.h"

#include <ImageResizerConstants.h>
#include <Settings.h>
#include <trace.h>

#include <common/logger/logger.h>
#include <common/telemetry/EtwTrace/EtwTrace.h>
#include <common/utils/context_menu_lifecycle.h>
#include <common/utils/elevation.h>
#include <common/utils/process_path.h>
#include <common/utils/resources.h>
#include <common/utils/winapi_error.h>

#pragma comment(lib, "rpcrt4.lib")

using namespace Microsoft::WRL;

HINSTANCE g_hInst = nullptr;
Shared::Trace::ETWTrace trace(L"ImageResizerContextMenu");

namespace
{
    constexpr DWORD kPipeBufferSize = 4096 * 4;
    constexpr DWORD kPipeTimeoutMs = 10000;

    void ensure_servicing_window()
    {
        context_menu_lifecycle::ensure_servicing_window(
            &g_hInst,
            L"Microsoft.PowerToys.ImageResizerContextMenu_",
            L"PowerToys.ImageResizerContextMenu.ServicingWindow",
            5000,
            Trace::ServicingWindowInitialization);
    }

    const std::wstring& get_context_menu_caption()
    {
        static const std::wstring caption = GET_RESOURCE_STRING_FALLBACK(IDS_IMAGERESIZER_CONTEXT_MENU_ENTRY, L"Resize with Image Resizer");
        return caption;
    }

    bool IsImageExtension(LPCWSTR filePath)
    {
        if (filePath == nullptr)
        {
            return false;
        }
        LPCWSTR ext = PathFindExtensionW(filePath);
        if (ext == nullptr || ext[0] == L'\0')
        {
            return false;
        }
        PERCEIVED type = PERCEIVED_TYPE_UNKNOWN;
        PERCEIVEDFLAG flag = PERCEIVEDFLAG_UNDEFINED;
        return SUCCEEDED(AssocGetPerceivedType(ext, &type, &flag, nullptr)) && type == PERCEIVED_TYPE_IMAGE;
    }

    bool WriteAllBytesOverlapped(HANDLE handle, const void* data, size_t byteCount, HANDLE ioEvent)
    {
        const auto* bytes = static_cast<const unsigned char*>(data);
        size_t offset = 0;
        while (offset < byteCount)
        {
            ResetEvent(ioEvent);
            const size_t remaining = byteCount - offset;
            const DWORD chunkSize = static_cast<DWORD>((std::min<size_t>)(remaining, (std::numeric_limits<DWORD>::max)()));
            OVERLAPPED ov{};
            ov.hEvent = ioEvent;
            DWORD written = 0;
            const BOOL ok = WriteFile(handle, bytes + offset, chunkSize, &written, &ov);
            if (!ok)
            {
                if (GetLastError() != ERROR_IO_PENDING)
                {
                    return false;
                }
                const DWORD waitRes = WaitForSingleObject(ioEvent, kPipeTimeoutMs);
                if (waitRes != WAIT_OBJECT_0)
                {
                    CancelIoEx(handle, &ov);
                    DWORD ignored = 0;
                    GetOverlappedResult(handle, &ov, &ignored, TRUE);
                    return false;
                }
                if (!GetOverlappedResult(handle, &ov, &written, FALSE))
                {
                    return false;
                }
            }
            if (written == 0)
            {
                return false;
            }
            offset += written;
        }
        return true;
    }
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID /*lpReserved*/)
{
    switch (ul_reason_for_call)
    {
    case DLL_PROCESS_ATTACH:
        g_hInst = hModule;
        Trace::RegisterProvider();
        break;
    case DLL_PROCESS_DETACH:
        Trace::UnregisterProvider();
        break;
    }
    return TRUE;
}

class __declspec(uuid("8F491918-259F-451A-950F-8C3EBF4864AF")) ImageResizerContextMenuCommand final :
    public RuntimeClass<RuntimeClassFlags<ClassicCom>, IExplorerCommand, IObjectWithSite>
{
public:
    IFACEMETHODIMP GetTitle(_In_opt_ IShellItemArray* /*items*/, _Outptr_result_nullonfailure_ PWSTR* name)
    {
        return SHStrDupW(get_context_menu_caption().c_str(), name);
    }

    IFACEMETHODIMP GetIcon(_In_opt_ IShellItemArray*, _Outptr_result_nullonfailure_ PWSTR* icon)
    {
        static const std::wstring iconResourcePath = get_module_folderpath(g_hInst) + L"\\Assets\\ImageResizer\\ImageResizer.ico";
        return SHStrDupW(iconResourcePath.c_str(), icon);
    }

    IFACEMETHODIMP GetToolTip(_In_opt_ IShellItemArray*, _Outptr_result_nullonfailure_ PWSTR* infoTip)
    {
        *infoTip = nullptr;
        return E_NOTIMPL;
    }

    IFACEMETHODIMP GetCanonicalName(_Out_ GUID* guidCommandName)
    {
        *guidCommandName = __uuidof(ImageResizerContextMenuCommand);
        return S_OK;
    }

    IFACEMETHODIMP GetState(_In_opt_ IShellItemArray* selection, _In_ BOOL /*okToBeSlow*/, _Out_ EXPCMDSTATE* cmdState)
    {
        if (cmdState == nullptr)
        {
            return E_INVALIDARG;
        }
        *cmdState = ECS_HIDDEN;

        if (!CSettingsInstance().GetEnabled() || selection == nullptr)
        {
            return S_OK;
        }

        ComPtr<IShellItem> firstItem;
        if (FAILED(selection->GetItemAt(0, &firstItem)) || !firstItem)
        {
            return S_OK;
        }
        LPWSTR itemPath = nullptr;
        if (SUCCEEDED(firstItem->GetDisplayName(SIGDN_FILESYSPATH, &itemPath)) && itemPath != nullptr)
        {
            if (IsImageExtension(itemPath))
            {
                *cmdState = ECS_ENABLED;
            }
            CoTaskMemFree(itemPath);
        }
        return S_OK;
    }

    IFACEMETHODIMP Invoke(_In_opt_ IShellItemArray* selection, _In_opt_ IBindCtx*) noexcept
    try
    {
        context_menu_lifecycle::activity_guard activity;
        if (!activity)
        {
            return HRESULT_FROM_WIN32(ERROR_SHUTDOWN_IN_PROGRESS);
        }
        if (selection != nullptr)
        {
            return ResizePictures(selection);
        }
        return S_OK;
    }
    CATCH_RETURN();

    IFACEMETHODIMP GetFlags(_Out_ EXPCMDFLAGS* flags)
    {
        *flags = ECF_DEFAULT;
        return S_OK;
    }

    IFACEMETHODIMP EnumSubCommands(_COM_Outptr_ IEnumExplorerCommand** enumCommands)
    {
        *enumCommands = nullptr;
        return E_NOTIMPL;
    }

    IFACEMETHODIMP SetSite(_In_ IUnknown* site) noexcept
    {
        m_site = site;
        return S_OK;
    }

    IFACEMETHODIMP GetSite(_In_ REFIID riid, _COM_Outptr_ void** site) noexcept
    {
        return m_site.CopyTo(riid, site);
    }

protected:
    ComPtr<IUnknown> m_site;

private:
    HRESULT ResizePictures(IShellItemArray* psiItemArray)
    {
        if (!CSettingsInstance().GetEnabled())
        {
            return S_OK;
        }

        trace.UpdateState(true);
        Trace::Invoked();

        const std::wstring moduleFolder = get_module_folderpath(g_hInst);
        const std::wstring exePath = moduleFolder + L"\\PowerToys.ImageResizer.exe";

        std::wstring pipeName(L"\\\\.\\pipe\\powertoys_imageresizerinput_");
        UUID uuid{};
        wchar_t* uuidChars = nullptr;
        if (UuidCreate(&uuid) != RPC_S_UUID_NO_ADDRESS &&
            UuidToStringW(&uuid, reinterpret_cast<RPC_WSTR*>(&uuidChars)) == RPC_S_OK &&
            uuidChars != nullptr)
        {
            pipeName += uuidChars;
            RpcStringFreeW(reinterpret_cast<RPC_WSTR*>(&uuidChars));
        }

        wil::unique_handle pipe(CreateNamedPipeW(
            pipeName.c_str(),
            PIPE_ACCESS_DUPLEX | WRITE_DAC | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
            PIPE_UNLIMITED_INSTANCES,
            kPipeBufferSize,
            kPipeBufferSize,
            0,
            nullptr));

        HRESULT hr = S_OK;
        if (!pipe)
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
            Logger::error(L"CreateNamedPipeW failed for {}: {:#010x}", pipeName, static_cast<uint32_t>(hr));
        }
        else
        {
            wil::unique_event stopEvent;
            wil::unique_event connectEvent;
            wil::unique_event writeEvent;
            if (!stopEvent.try_create(wil::EventOptions::ManualReset, nullptr) ||
                !connectEvent.try_create(wil::EventOptions::ManualReset, nullptr) ||
                !writeEvent.try_create(wil::EventOptions::ManualReset, nullptr))
            {
                hr = HRESULT_FROM_WIN32(GetLastError());
            }

            if (SUCCEEDED(hr))
            {
                HRESULT connectHr = E_FAIL;
                std::thread connectThread([pipeHandle = pipe.get(), stopHandle = stopEvent.get(), ovHandle = connectEvent.get(), &connectHr]() {
                    OVERLAPPED ov{};
                    ov.hEvent = ovHandle;
                    if (ConnectNamedPipe(pipeHandle, &ov))
                    {
                        connectHr = S_OK;
                        return;
                    }
                    const DWORD err = GetLastError();
                    if (err == ERROR_PIPE_CONNECTED)
                    {
                        connectHr = S_OK;
                        return;
                    }
                    if (err != ERROR_IO_PENDING)
                    {
                        connectHr = HRESULT_FROM_WIN32(err);
                        return;
                    }
                    HANDLE waitHandles[2] = { stopHandle, ovHandle };
                    const DWORD waitRes = WaitForMultipleObjects(2, waitHandles, FALSE, kPipeTimeoutMs);
                    if (waitRes == WAIT_OBJECT_0 + 1)
                    {
                        DWORD transferred = 0;
                        connectHr = GetOverlappedResult(pipeHandle, &ov, &transferred, FALSE)
                            ? S_OK
                            : HRESULT_FROM_WIN32(GetLastError());
                    }
                    else
                    {
                        CancelIoEx(pipeHandle, &ov);
                        DWORD transferred = 0;
                        GetOverlappedResult(pipeHandle, &ov, &transferred, TRUE);
                        connectHr = (waitRes == WAIT_TIMEOUT) ? HRESULT_FROM_WIN32(ERROR_TIMEOUT) : E_ABORT;
                    }
                });

                auto ensureJoined = wil::scope_exit([&] {
                    stopEvent.SetEvent();
                    if (connectThread.joinable())
                    {
                        connectThread.join();
                    }
                });

                const bool launched = RunNonElevatedEx(exePath, pipeName, moduleFolder);
                if (!launched)
                {
                    hr = E_FAIL;
                    stopEvent.SetEvent();
                    connectThread.join();
                    pipe.reset();
                }
                else
                {
                    connectThread.join();
                    hr = connectHr;
                    if (FAILED(hr))
                    {
                        pipe.reset();
                    }
                }

                if (SUCCEEDED(hr) && pipe)
                {
                    DWORD fileCount = 0;
                    if (SUCCEEDED(psiItemArray->GetCount(&fileCount)))
                    {
                        for (DWORD i = 0; i < fileCount; ++i)
                        {
                            ComPtr<IShellItem> shellItem;
                            if (SUCCEEDED(psiItemArray->GetItemAt(i, &shellItem)) && shellItem)
                            {
                                LPWSTR itemName = nullptr;
                                if (SUCCEEDED(shellItem->GetDisplayName(SIGDN_FILESYSPATH, &itemName)) && itemName != nullptr)
                                {
                                    std::wstring line(itemName);
                                    CoTaskMemFree(itemName);
                                    line.append(L"\r\n");
                                    if (!WriteAllBytesOverlapped(pipe.get(), line.data(), line.size() * sizeof(wchar_t), writeEvent.get()))
                                    {
                                        hr = HRESULT_FROM_WIN32(GetLastError());
                                        break;
                                    }
                                }
                            }
                        }
                    }
                    pipe.reset();
                }
            }
        }

        Trace::InvokedRet(hr);
        trace.Flush();
        trace.UpdateState(false);
        return hr;
    }
};

CoCreatableClass(ImageResizerContextMenuCommand)
CoCreatableClassWrlCreatorMapInclude(ImageResizerContextMenuCommand)

STDAPI DllGetActivationFactory(_In_ HSTRING activatableClassId, _COM_Outptr_ IActivationFactory** factory)
{
    ensure_servicing_window();
    return Module<ModuleType::InProc>::GetModule().GetActivationFactory(activatableClassId, factory);
}

STDAPI DllCanUnloadNow()
{
    return Module<InProc>::GetModule().GetObjectCount() == 0 ? S_OK : S_FALSE;
}

STDAPI DllGetClassObject(_In_ REFCLSID rclsid, _In_ REFIID riid, _COM_Outptr_ void** instance)
{
    ensure_servicing_window();
    return Module<InProc>::GetModule().GetClassObject(rclsid, riid, instance);
}
