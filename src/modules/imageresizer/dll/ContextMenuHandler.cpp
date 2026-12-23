#include "pch.h"
#include "ContextMenuHandler.h"

#include <ImageResizerConstants.h>
#include <Settings.h>
#include <trace.h>

#include <common/logger/logger.h>
#include <common/themes/icon_helpers.h>
#include <common/utils/HDropIterator.h>
#include <common/utils/process_path.h>
#include <common/utils/resources.h>

#include <algorithm>
#include <format>
#include <limits>
#include <strsafe.h>

#include "dllmain.h"

namespace
{
    SRWLOCK g_iconLock = SRWLOCK_INIT;
    HBITMAP g_cachedIconBitmap = nullptr;

    HBITMAP GetCachedMenuIconBitmap()
    {
        AcquireSRWLockExclusive(&g_iconLock);
        if (g_cachedIconBitmap == nullptr)
        {
            const int cx = GetSystemMetrics(SM_CXSMICON);
            const int cy = GetSystemMetrics(SM_CYSMICON);
            HICON hIcon = static_cast<HICON>(LoadImageW(g_hInst_imageResizer, MAKEINTRESOURCEW(IDI_RESIZE_PICTURES), IMAGE_ICON, cx, cy, 0));
            if (hIcon != nullptr)
            {
                g_cachedIconBitmap = CreateBitmapFromIcon(hIcon, cx, cy);
                DestroyIcon(hIcon);
            }
        }
        HBITMAP result = g_cachedIconBitmap;
        ReleaseSRWLockExclusive(&g_iconLock);
        return result;
    }

    const std::wstring& GetContextMenuCaption()
    {
        static const std::wstring caption = GET_RESOURCE_STRING_FALLBACK(IDS_IMAGERESIZER_CONTEXT_MENU_ENTRY, L"Resize with Image Resizer");
        return caption;
    }

    const std::wstring& GetContextMenuCaptionHere()
    {
        static const std::wstring caption = GET_RESOURCE_STRING_FALLBACK(IDS_IMAGERESIZER_CONTEXT_MENU_ENTRY_HERE, L"Resize with Image Resizer here");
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
}

void CContextMenuHandler::CleanupCachedIcon() noexcept
{
    AcquireSRWLockExclusive(&g_iconLock);
    if (g_cachedIconBitmap != nullptr)
    {
        DeleteObject(g_cachedIconBitmap);
        g_cachedIconBitmap = nullptr;
    }
    ReleaseSRWLockExclusive(&g_iconLock);
}

CContextMenuHandler::CContextMenuHandler()
{
    ModuleAddRef();
}

CContextMenuHandler::~CContextMenuHandler()
{
    Uninitialize();
    ModuleRelease();
}

HRESULT CContextMenuHandler::s_CreateInstance(_In_opt_ IUnknown* punkOuter, _In_ REFIID riid, _Outptr_ void** ppv)
{
    *ppv = nullptr;
    if (punkOuter != nullptr)
    {
        return CLASS_E_NOAGGREGATION;
    }
    Microsoft::WRL::ComPtr<CContextMenuHandler> handler;
    handler.Attach(new (std::nothrow) CContextMenuHandler());
    if (!handler)
    {
        return E_OUTOFMEMORY;
    }
    return handler->QueryInterface(riid, ppv);
}

IFACEMETHODIMP CContextMenuHandler::QueryInterface(_In_ REFIID riid, _COM_Outptr_ void** ppv)
{
    static const QITAB qit[] = {
        QITABENT(CContextMenuHandler, IShellExtInit),
        QITABENT(CContextMenuHandler, IContextMenu),
        QITABENT(CContextMenuHandler, IExplorerCommand),
        { nullptr, 0 }
    };
    return QISearch(this, qit, riid, ppv);
}

IFACEMETHODIMP_(ULONG) CContextMenuHandler::AddRef()
{
    return static_cast<ULONG>(++m_refCount);
}

IFACEMETHODIMP_(ULONG) CContextMenuHandler::Release()
{
    const long refCount = --m_refCount;
    if (refCount == 0)
    {
        delete this;
    }
    return static_cast<ULONG>(refCount);
}

void CContextMenuHandler::Uninitialize() noexcept
{
    if (m_pidlFolder != nullptr)
    {
        CoTaskMemFree(m_pidlFolder);
        m_pidlFolder = nullptr;
    }
    m_pdtobj.Reset();
    m_initializedEnabled = false;
}

IFACEMETHODIMP CContextMenuHandler::Initialize(_In_opt_ PCIDLIST_ABSOLUTE pidlFolder, _In_opt_ IDataObject* pdtobj, _In_opt_ HKEY /*hkeyProgID*/)
{
    Uninitialize();

    if (!CSettingsInstance().GetEnabled())
    {
        return E_FAIL;
    }

    m_initializedEnabled = true;

    if (pidlFolder != nullptr)
    {
        m_pidlFolder = ILClone(pidlFolder);
    }
    if (pdtobj != nullptr)
    {
        m_pdtobj = pdtobj;
    }
    return S_OK;
}

IFACEMETHODIMP CContextMenuHandler::QueryContextMenu(_In_ HMENU hmenu, UINT indexMenu, UINT idCmdFirst, UINT /*idCmdLast*/, UINT uFlags)
{
    if (uFlags & (CMF_DEFAULTONLY | CMF_VERBSONLY | CMF_OPTIMIZEFORINVOKE))
    {
        return MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_NULL, 0);
    }
    if (!m_pdtobj)
    {
        return MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_NULL, 0);
    }
    if (!m_initializedEnabled && !CSettingsInstance().GetEnabled())
    {
        return E_FAIL;
    }

    HDropIterator it(m_pdtobj.Get());
    it.First();
    if (it.IsDone())
    {
        return MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_NULL, 0);
    }

    LPWSTR firstPath = it.CurrentItem();
    if (firstPath == nullptr)
    {
        return E_FAIL;
    }
    const bool isImage = IsImageExtension(firstPath);
    free(firstPath);
    if (!isImage)
    {
        return MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_NULL, 0);
    }

    const bool dragDrop = (m_pidlFolder != nullptr);
    wchar_t label[128]{};
    wcscpy_s(label, ARRAYSIZE(label), (dragDrop ? GetContextMenuCaptionHere() : GetContextMenuCaption()).c_str());

    MENUITEMINFOW mii{};
    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_STRING | MIIM_FTYPE | MIIM_ID | MIIM_STATE;
    mii.fType = MFT_STRING;
    mii.wID = idCmdFirst + ID_RESIZE_PICTURES;
    mii.fState = MFS_ENABLED;
    mii.dwTypeData = label;

    if (HBITMAP bmp = GetCachedMenuIconBitmap())
    {
        mii.fMask |= MIIM_BITMAP;
        mii.hbmpItem = bmp;
    }

    if (dragDrop)
    {
        MENUITEMINFOW existing{};
        existing.cbSize = sizeof(existing);
        existing.fMask = MIIM_FTYPE;
        if (GetMenuItemInfoW(hmenu, indexMenu, TRUE, &existing) && existing.fType == MFT_SEPARATOR)
        {
            ++indexMenu;
        }
    }

    if (!InsertMenuItemW(hmenu, indexMenu, TRUE, &mii))
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    return MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_NULL, 1);
}

IFACEMETHODIMP CContextMenuHandler::GetCommandString(UINT_PTR idCmd, UINT uType, _In_opt_ UINT* /*pReserved*/, LPSTR pszName, UINT cchMax)
{
    if (idCmd != ID_RESIZE_PICTURES)
    {
        return E_INVALIDARG;
    }
    switch (uType)
    {
    case GCS_VERBW:
        return StringCchCopyW(reinterpret_cast<LPWSTR>(pszName), cchMax, RESIZE_PICTURES_VERBW);
    case GCS_VALIDATEA:
    case GCS_VALIDATEW:
        return S_OK;
    default:
        return E_NOTIMPL;
    }
}

IFACEMETHODIMP CContextMenuHandler::InvokeCommand(_In_ CMINVOKECOMMANDINFO* pici)
{
    if (pici == nullptr)
    {
        return E_INVALIDARG;
    }

    m_etwTrace.UpdateState(true);
    Trace::Invoked();
    HRESULT hr = E_FAIL;

    const bool unicode = (pici->cbSize == sizeof(CMINVOKECOMMANDINFOEX)) && ((pici->fMask & CMIC_MASK_UNICODE) != 0);
    if (unicode && HIWORD(reinterpret_cast<CMINVOKECOMMANDINFOEX*>(pici)->lpVerbW))
    {
        if (wcscmp(reinterpret_cast<CMINVOKECOMMANDINFOEX*>(pici)->lpVerbW, RESIZE_PICTURES_VERBW) == 0)
        {
            hr = ResizePictures(pici, nullptr);
        }
    }
    else if (!HIWORD(pici->lpVerb) && LOWORD(pici->lpVerb) == ID_RESIZE_PICTURES)
    {
        hr = ResizePictures(pici, nullptr);
    }

    Trace::InvokedRet(hr);
    m_etwTrace.Flush();
    m_etwTrace.UpdateState(false);
    return hr;
}

HRESULT CContextMenuHandler::ResizePictures(_In_opt_ CMINVOKECOMMANDINFO* pici, _In_opt_ IShellItemArray* psiItemArray)
{
    const std::wstring moduleFolder = get_module_folderpath(g_hInst_imageResizer);
    const std::wstring exePath = moduleFolder + L"\\PowerToys.ImageResizer.exe";

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE rawRead = nullptr;
    HANDLE rawWrite = nullptr;
    if (!CreatePipe(&rawRead, &rawWrite, &sa, 0))
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    wil::unique_handle readPipe(rawRead);
    wil::unique_handle writePipe(rawWrite);

    if (!SetHandleInformation(writePipe.get(), HANDLE_FLAG_INHERIT, 0))
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    std::wstring commandLine = std::format(L"\"{}\"", exePath);
    if (m_pidlFolder != nullptr)
    {
        wchar_t folderPath[MAX_PATH]{};
        if (SHGetPathFromIDListW(m_pidlFolder, folderPath))
        {
            commandLine += std::format(L" /d \"{}\"", folderPath);
        }
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.hStdInput = readPipe.get();
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = (pici != nullptr) ? static_cast<WORD>(pici->nShow) : SW_SHOWNORMAL;

    PROCESS_INFORMATION pi{};
    const BOOL created = CreateProcessW(
        exePath.c_str(),
        commandLine.data(),
        nullptr,
        nullptr,
        TRUE,
        0,
        nullptr,
        moduleFolder.c_str(),
        &si,
        &pi);
    readPipe.reset();

    if (!created)
    {
        const HRESULT hr = HRESULT_FROM_WIN32(GetLastError());
        Logger::error(L"ImageResizerExt: CreateProcessW failed for {}: {:#010x}", exePath, static_cast<uint32_t>(hr));
        return hr;
    }

    wil::unique_handle procHandle(pi.hProcess);
    wil::unique_handle threadHandle(pi.hThread);

    HRESULT hr = S_OK;
    if (psiItemArray == nullptr)
    {
        if (m_pdtobj)
        {
            HDropIterator it(m_pdtobj.Get());
            for (it.First(); !it.IsDone(); it.Next())
            {
                LPWSTR item = it.CurrentItem();
                if (item == nullptr)
                {
                    continue;
                }
                std::wstring line(item);
                free(item);
                line.append(L"\r\n");
                if (!WriteAllBytes(writePipe.get(), line.data(), line.size() * sizeof(wchar_t)))
                {
                    hr = HRESULT_FROM_WIN32(GetLastError());
                    break;
                }
            }
        }
    }
    else
    {
        DWORD count = 0;
        if (SUCCEEDED(psiItemArray->GetCount(&count)))
        {
            for (DWORD i = 0; i < count; ++i)
            {
                Microsoft::WRL::ComPtr<IShellItem> item;
                if (SUCCEEDED(psiItemArray->GetItemAt(i, &item)) && item)
                {
                    LPWSTR path = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path != nullptr)
                    {
                        std::wstring line(path);
                        CoTaskMemFree(path);
                        line.append(L"\r\n");
                        if (!WriteAllBytes(writePipe.get(), line.data(), line.size() * sizeof(wchar_t)))
                        {
                            hr = HRESULT_FROM_WIN32(GetLastError());
                            break;
                        }
                    }
                }
            }
        }
    }

    writePipe.reset();
    return hr;
}

IFACEMETHODIMP CContextMenuHandler::GetTitle(_In_opt_ IShellItemArray* /*psiItemArray*/, _Outptr_result_nullonfailure_ LPWSTR* ppszName)
{
    return SHStrDupW(GetContextMenuCaption().c_str(), ppszName);
}

IFACEMETHODIMP CContextMenuHandler::GetIcon(_In_opt_ IShellItemArray* /*psiItemArray*/, _Outptr_result_nullonfailure_ LPWSTR* ppszIcon)
{
    static const std::wstring iconResourcePath = get_module_filename(g_hInst_imageResizer) + L",-" + std::to_wstring(IDI_RESIZE_PICTURES);
    return SHStrDupW(iconResourcePath.c_str(), ppszIcon);
}

IFACEMETHODIMP CContextMenuHandler::GetToolTip(_In_opt_ IShellItemArray* /*psiItemArray*/, _Outptr_result_nullonfailure_ LPWSTR* ppszInfotip)
{
    *ppszInfotip = nullptr;
    return E_NOTIMPL;
}

IFACEMETHODIMP CContextMenuHandler::GetCanonicalName(_Out_ GUID* pguidCommandName)
{
    *pguidCommandName = CLSID_ImageResizerContextMenuHandler;
    return S_OK;
}

IFACEMETHODIMP CContextMenuHandler::GetState(_In_opt_ IShellItemArray* psiItemArray, BOOL /*fOkToBeSlow*/, _Out_ EXPCMDSTATE* pCmdState)
{
    if (pCmdState == nullptr)
    {
        return E_INVALIDARG;
    }
    *pCmdState = ECS_HIDDEN;
    if (psiItemArray == nullptr || !CSettingsInstance().GetEnabled())
    {
        return S_OK;
    }
    Microsoft::WRL::ComPtr<IShellItem> item;
    if (FAILED(psiItemArray->GetItemAt(0, &item)) || !item)
    {
        return S_OK;
    }
    LPWSTR path = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path != nullptr)
    {
        if (IsImageExtension(path))
        {
            *pCmdState = ECS_ENABLED;
        }
        CoTaskMemFree(path);
    }
    return S_OK;
}

IFACEMETHODIMP CContextMenuHandler::GetFlags(_Out_ EXPCMDFLAGS* pFlags)
{
    *pFlags = ECF_DEFAULT;
    return S_OK;
}

IFACEMETHODIMP CContextMenuHandler::EnumSubCommands(_COM_Outptr_ IEnumExplorerCommand** ppEnum)
{
    *ppEnum = nullptr;
    return E_NOTIMPL;
}

IFACEMETHODIMP CContextMenuHandler::Invoke(_In_opt_ IShellItemArray* psiItemArray, _In_opt_ IBindCtx* /*pbc*/)
{
    m_etwTrace.UpdateState(true);
    Trace::Invoked();
    const HRESULT hr = ResizePictures(nullptr, psiItemArray);
    Trace::InvokedRet(hr);
    m_etwTrace.Flush();
    m_etwTrace.UpdateState(false);
    return hr;
}
