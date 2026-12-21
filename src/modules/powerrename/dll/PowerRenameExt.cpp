#include "pch.h"
#include "PowerRenameExt.h"
#include <trace.h>
#include <Helpers.h>
#include <common/themes/icon_helpers.h>
#include <Settings.h>
#include "resource.h"

#include <algorithm>
#include <format>
#include <limits>
#include <common/logger/logger.h>
#include <common/utils/HDropIterator.h>
#include <common/utils/resources.h>
#include <common/utils/package.h>
#include <common/utils/process_path.h>

extern HINSTANCE g_hInst;

namespace
{
    const std::wstring& get_context_menu_caption()
    {
        static const std::wstring caption = GET_RESOURCE_STRING_FALLBACK(IDS_POWERRENAME_CONTEXT_MENU_ENTRY, L"Rename with PowerRename");
        return caption;
    }

    bool WriteAllBytes(HANDLE handle, const void* data, size_t byteCount)
    {
        const auto* bytes = static_cast<const unsigned char*>(data);
        size_t offset = 0;
        while (offset < byteCount)
        {
            const size_t remaining = byteCount - offset;
            const DWORD chunkSize = static_cast<DWORD>(std::min<size_t>(remaining, std::numeric_limits<DWORD>::max()));
            DWORD written = 0;
            if (!WriteFile(handle, bytes + offset, chunkSize, &written, nullptr) || written == 0)
            {
                return false;
            }
            offset += written;
        }
        return true;
    }
}

struct InvokeStruct
{
    HWND hwndParent;
    IStream* pstrm;
};

CPowerRenameMenu::CPowerRenameMenu()
{
    ModuleAddRef();
}

CPowerRenameMenu::~CPowerRenameMenu()
{
    m_spdo = nullptr;
    if (m_hbmpIcon != nullptr)
    {
        DeleteObject(m_hbmpIcon);
        m_hbmpIcon = nullptr;
    }
    ModuleRelease();
}

HRESULT CPowerRenameMenu::s_CreateInstance(_In_opt_ IUnknown*, _In_ REFIID riid, _Outptr_ void** ppv)
{
    *ppv = nullptr;
    HRESULT hr = E_OUTOFMEMORY;
    CPowerRenameMenu* pprm = new CPowerRenameMenu();
    if (pprm)
    {
        hr = pprm->QueryInterface(riid, ppv);
        pprm->Release();
    }
    return hr;
}

// IShellExtInit
HRESULT CPowerRenameMenu::Initialize(_In_opt_ PCIDLIST_ABSOLUTE idlist, _In_ IDataObject* pdtobj, HKEY)
{
    // Cache the data object to be used later; enabled/settings checks happen in QueryContextMenu
    // so double-clicks (CMF_DEFAULTONLY) and repeated checks don't duplicate work.
    m_spdo = nullptr;
    if (idlist != NULL)
    {
        Microsoft::WRL::ComPtr<IShellItemArray> spsia;
        if (SUCCEEDED(SHCreateShellItemArrayFromIDLists(1, &idlist, &spsia)) && spsia != NULL)
        {
            spsia->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&m_spdo));
        }
    }
    else
    {
        m_spdo = pdtobj;
    }

    return S_OK;
}

// IContextMenu
HRESULT CPowerRenameMenu::QueryContextMenu(HMENU hMenu, UINT index, UINT uIDFirst, UINT, UINT uFlags)
{
    if (!m_spdo || (uFlags & (CMF_DEFAULTONLY | CMF_VERBSONLY | CMF_OPTIMIZEFORINVOKE)))
    {
        return MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_NULL, 0);
    }

    // Check if we have disabled ourselves
    if (!CSettingsInstance().GetEnabled())
        return E_FAIL;

    // Check if we should only be on the extended context menu
    if (CSettingsInstance().GetExtendedContextMenuOnly() && (!(uFlags & CMF_EXTENDEDVERBS)))
        return E_FAIL;

    // Check if at least one of the selected items is actually renamable.
    if (!DataObjectContainsRenamableItem(m_spdo.Get()))
        return E_FAIL;

    wchar_t menuName[128] = { 0 };
    wcscpy_s(menuName, ARRAYSIZE(menuName), get_context_menu_caption().c_str());

    MENUITEMINFO mii;
    mii.cbSize = sizeof(MENUITEMINFO);
    mii.fMask = MIIM_STRING | MIIM_FTYPE | MIIM_ID | MIIM_STATE;
    mii.wID = uIDFirst++;
    mii.fType = MFT_STRING;
    mii.dwTypeData = (PWSTR)menuName;
    mii.fState = MFS_ENABLED;

    if (CSettingsInstance().GetShowIconOnMenu())
    {
        if (m_hbmpIcon == nullptr)
        {
            HICON hIcon = static_cast<HICON>(LoadImage(g_hInst, MAKEINTRESOURCE(IDI_RENAME), IMAGE_ICON, 16, 16, 0));
            if (hIcon)
            {
                m_hbmpIcon = CreateBitmapFromIcon(hIcon);
                DestroyIcon(hIcon);
            }
        }
        if (m_hbmpIcon != nullptr)
        {
            mii.fMask |= MIIM_BITMAP;
            mii.hbmpItem = m_hbmpIcon;
        }
    }

    if (!InsertMenuItem(hMenu, index, TRUE, &mii))
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    return MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_NULL, 1);
}

HRESULT CPowerRenameMenu::InvokeCommand(_In_ LPCMINVOKECOMMANDINFO pici)
{
    return RunPowerRename(pici, nullptr);
}

HRESULT CPowerRenameMenu::RunPowerRename(CMINVOKECOMMANDINFO* pici, IShellItemArray* psiItemArray)
{
    m_etwTrace.UpdateState(true);

    HRESULT hr = E_FAIL;

    if (CSettingsInstance().GetEnabled() &&
        pici && (IS_INTRESOURCE(pici->lpVerb)) &&
        (LOWORD(pici->lpVerb) == 0))
    {
        Trace::Invoked();
        // Set the application path based on the location of the dll
        std::wstring path = get_module_folderpath(g_hInst);
        path += L"\\PowerToys.PowerRename.exe";

        // Create an anonymous pipe to stream filenames
        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(SECURITY_ATTRIBUTES);
        sa.lpSecurityDescriptor = nullptr;
        sa.bInheritHandle = TRUE;

        HANDLE rawReadPipe = nullptr;
        HANDLE rawWritePipe = nullptr;
        if (!CreatePipe(&rawReadPipe, &rawWritePipe, &sa, 0))
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
            Logger::error(L"CreatePipe failed for PowerRename launch: {:#010x}", static_cast<uint32_t>(hr));
            return hr;
        }
        wil::unique_handle readPipe(rawReadPipe);
        wil::unique_handle writePipe(rawWritePipe);

        if (!SetHandleInformation(writePipe.get(), HANDLE_FLAG_INHERIT, 0))
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
            Logger::error(L"SetHandleInformation failed for PowerRename pipe: {:#010x}", static_cast<uint32_t>(hr));
            return hr;
        }

        std::wstring commandLine = std::format(L"\"{}\"", path);

        STARTUPINFOW startupInfo{};
        startupInfo.cb = sizeof(STARTUPINFOW);
        startupInfo.hStdInput = readPipe.get();
        startupInfo.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
        startupInfo.wShowWindow = static_cast<WORD>(pici->nShow);

        PROCESS_INFORMATION processInformation{};
        const BOOL created = CreateProcessW(
            nullptr,
            commandLine.data(),
            nullptr,
            nullptr,
            TRUE,
            0,
            nullptr,
            nullptr,
            &startupInfo,
            &processInformation);

        // Close the read end in the parent immediately after CreateProcessW (whether it succeeded or failed).
        readPipe.reset();

        if (!created)
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
            Logger::error(L"CreateProcessW failed for {}: {:#010x}", path, static_cast<uint32_t>(hr));
            Trace::InvokedRet(hr);
            m_etwTrace.Flush();
            m_etwTrace.UpdateState(false);
            return hr;
        }

        wil::unique_handle processHandle(processInformation.hProcess);
        wil::unique_handle threadHandle(processInformation.hThread);
        hr = S_OK;

        // psiItemArray is NULL if called from InvokeCommand. This part is used for the MSI installer. It is not NULL if it is called from Invoke (MSIX).
        if (!psiItemArray)
        {
            if (m_spdo)
            {
                // Stream the input files
                HDropIterator i(m_spdo.Get());
                for (i.First(); !i.IsDone(); i.Next())
                {
                    std::wstring fileName(i.CurrentItem());
                    // File name can't contain '?'
                    fileName.push_back(L'?');

                    if (!WriteAllBytes(writePipe.get(), fileName.data(), fileName.size() * sizeof(wchar_t)))
                    {
                        hr = HRESULT_FROM_WIN32(GetLastError());
                        Logger::warn(L"Failed writing item path to PowerRename pipe: {:#010x}", static_cast<uint32_t>(hr));
                        break;
                    }
                }
            }
        }
        else
        {
            // m_spdo will be NULL when invoked from the MSIX build as Initialize is never called (IShellExtInit functions aren't called in case of MSIX).
            DWORD fileCount = 0;
            // Gets the list of files currently selected using the IShellItemArray
            if (SUCCEEDED(psiItemArray->GetCount(&fileCount)))
            {
                // Iterate over the list of files
                for (DWORD i = 0; i < fileCount; i++)
                {
                    Microsoft::WRL::ComPtr<IShellItem> shellItem;
                    if (SUCCEEDED(psiItemArray->GetItemAt(i, &shellItem)) && shellItem)
                    {
                        LPWSTR itemName = nullptr;
                        // Retrieves the entire file system path of the file from its shell item
                        if (SUCCEEDED(shellItem->GetDisplayName(SIGDN_FILESYSPATH, &itemName)) && itemName)
                        {
                            std::wstring fileName(itemName);
                            CoTaskMemFree(itemName);
                            // File name can't contain '?'
                            fileName.push_back(L'?');
                            // Write the file path into the input stream for PowerRename
                            if (!WriteAllBytes(writePipe.get(), fileName.data(), fileName.size() * sizeof(wchar_t)))
                            {
                                hr = HRESULT_FROM_WIN32(GetLastError());
                                Logger::warn(L"Failed writing item path to PowerRename pipe: {:#010x}", static_cast<uint32_t>(hr));
                                break;
                            }
                        }
                    }
                }
            }
        }

        writePipe.reset();
    }
    Trace::InvokedRet(hr);

    m_etwTrace.Flush();
    m_etwTrace.UpdateState(false);

    return hr;
}

HRESULT __stdcall CPowerRenameMenu::GetTitle(IShellItemArray* /*psiItemArray*/, LPWSTR* ppszName)
{
    return SHStrDup(get_context_menu_caption().c_str(), ppszName);
}

HRESULT __stdcall CPowerRenameMenu::GetIcon(IShellItemArray* /*psiItemArray*/, LPWSTR* ppszIcon)
{
    if (!CSettingsInstance().GetShowIconOnMenu())
    {
        *ppszIcon = nullptr;
        return E_NOTIMPL;
    }

    static const std::wstring iconResourcePath = get_module_filename() + L",-" + std::to_wstring(IDI_RENAME);
    return SHStrDup(iconResourcePath.c_str(), ppszIcon);
}

HRESULT __stdcall CPowerRenameMenu::GetToolTip(IShellItemArray* /*psiItemArray*/, LPWSTR* ppszInfotip)
{
    *ppszInfotip = nullptr;
    return E_NOTIMPL;
}

HRESULT __stdcall CPowerRenameMenu::GetCanonicalName(GUID* pguidCommandName)
{
    *pguidCommandName = __uuidof(this);
    return S_OK;
}

HRESULT __stdcall CPowerRenameMenu::GetState(IShellItemArray* /*psiItemArray*/, BOOL /*fOkToBeSlow*/, EXPCMDSTATE* pCmdState)
{
    *pCmdState = CSettingsInstance().GetEnabled() ? ECS_ENABLED : ECS_HIDDEN;
    return S_OK;
}

//#define DEBUG_TELL_PID

HRESULT __stdcall CPowerRenameMenu::Invoke(IShellItemArray* psiItemArray, IBindCtx* /*pbc*/)
{
#if defined(DEBUG_TELL_PID)
    wchar_t buffer[256];
    swprintf_s(buffer, L"%d", GetCurrentProcessId());
    MessageBoxW(nullptr, buffer, L"PID", MB_OK);
#endif
    m_etwTrace.UpdateState(true);

    Trace::Invoked();
    InvokeStruct* pInvokeData = new (std::nothrow) InvokeStruct;
    HRESULT hr = E_OUTOFMEMORY;
    if (pInvokeData)
    {
        pInvokeData->hwndParent = nullptr;
        hr = CoMarshalInterThreadInterfaceInStream(__uuidof(psiItemArray), psiItemArray, &(pInvokeData->pstrm));
        if (!SUCCEEDED(hr))
        {
            return E_FAIL;
        }
        // Prevent Shutting down before PowerRenameUI is created
        ModuleAddRef();
        hr = RunPowerRename(nullptr, psiItemArray);
    }
    Trace::InvokedRet(hr);

    m_etwTrace.Flush();
    m_etwTrace.UpdateState(false);
    return S_OK;
}

HRESULT __stdcall CPowerRenameMenu::GetFlags(EXPCMDFLAGS* pFlags)
{
    *pFlags = ECF_DEFAULT;
    return S_OK;
}

HRESULT __stdcall CPowerRenameMenu::EnumSubCommands(IEnumExplorerCommand** ppEnum)
{
    *ppEnum = nullptr;
    return E_NOTIMPL;
}
