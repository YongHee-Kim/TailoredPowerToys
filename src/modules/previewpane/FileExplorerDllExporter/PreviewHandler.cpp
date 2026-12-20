#include "pch.h"
#include "PreviewHandler.h"

#include <cstdint>
#include <shellapi.h>
#include <Shlwapi.h>
#include <sstream>
#include <string>

#include <common/logger/logger.h>
#include <common/SettingsAPI/settings_helpers.h>
#include <common/utils/process_path.h>
#include <common/Themes/windows_colors.h>

extern HINSTANCE g_hInst;
extern long g_cDllRef;

PreviewHandler::PreviewHandler(std::string name, std::wstring logFilePath, const wchar_t* resizeEvent, std::wstring exeName) :
    m_cRef(1),
    m_hwndParent(NULL),
    m_rcParent(),
    m_punkSite(NULL),
    m_process(NULL),
    m_resizeEvent(nullptr),
    m_backgroundBrush(nullptr),
    m_previousBackgroundBrush(0),
    m_hasPreviousBackgroundBrush(false),
    m_resizeEventName(resizeEvent ? resizeEvent : L""),
    m_exeName(std::move(exeName))
{
    if (!m_resizeEventName.empty())
    {
        m_resizeEvent = CreateEventW(nullptr, FALSE, FALSE, m_resizeEventName.c_str());
    }

    Logger::init(name, logFilePath, PTSettingsHelper::get_log_settings_file_location());

    InterlockedIncrement(&g_cDllRef);
}

PreviewHandler::~PreviewHandler()
{
    Unload();

    if (m_punkSite)
    {
        m_punkSite->Release();
        m_punkSite = nullptr;
    }

    InterlockedDecrement(&g_cDllRef);
}

#pragma region IUnknown

IFACEMETHODIMP PreviewHandler::QueryInterface(REFIID riid, void** ppv)
{
    static const QITAB qit[] = {
        QITABENT(PreviewHandler, IPreviewHandler),
        QITABENT(PreviewHandler, IInitializeWithFile),
        QITABENT(PreviewHandler, IPreviewHandlerVisuals),
        QITABENT(PreviewHandler, IOleWindow),
        QITABENT(PreviewHandler, IObjectWithSite),
        { 0 },
    };
    return QISearch(this, qit, riid, ppv);
}

IFACEMETHODIMP_(ULONG)
PreviewHandler::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

IFACEMETHODIMP_(ULONG)
PreviewHandler::Release()
{
    ULONG cRef = InterlockedDecrement(&m_cRef);
    if (0 == cRef)
    {
        delete this;
    }
    return cRef;
}

#pragma endregion

#pragma region IInitializationWithFile

IFACEMETHODIMP PreviewHandler::Initialize(LPCWSTR pszFilePath, DWORD /*grfMode*/)
{
    if (!pszFilePath)
    {
        return E_INVALIDARG;
    }

    m_filePath = pszFilePath;
    return S_OK;
}

#pragma endregion

#pragma region IPreviewHandler

IFACEMETHODIMP PreviewHandler::SetWindow(HWND hwnd, const RECT* prc)
{
    if (hwnd && prc)
    {
        m_hwndParent = hwnd;
        m_rcParent = *prc;
    }
    return S_OK;
}

IFACEMETHODIMP PreviewHandler::SetFocus()
{
    return S_OK;
}

IFACEMETHODIMP PreviewHandler::QueryFocus(HWND* phwnd)
{
    HRESULT hr = E_INVALIDARG;
    if (phwnd)
    {
        *phwnd = ::GetFocus();
        if (*phwnd)
        {
            hr = S_OK;
        }
        else
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
        }
    }
    return hr;
}

IFACEMETHODIMP PreviewHandler::TranslateAccelerator(MSG* pmsg)
{
    HRESULT hr = S_FALSE;
    IPreviewHandlerFrame* pFrame = NULL;
    if (m_punkSite && SUCCEEDED(m_punkSite->QueryInterface(&pFrame)))
    {
        hr = pFrame->TranslateAccelerator(pmsg);

        pFrame->Release();
    }
    return hr;
}

IFACEMETHODIMP PreviewHandler::SetRect(const RECT* prc)
{
    HRESULT hr = E_INVALIDARG;
    if (prc != NULL)
    {
        if (m_rcParent.left == 0 && m_rcParent.top == 0 && m_rcParent.right == 0 && m_rcParent.bottom == 0 && (prc->left != 0 || prc->top != 0 || prc->right != 0 || prc->bottom != 0))
        {
            // Preview handler position first initialization; start the first preview.
            m_rcParent = *prc;
            DoPreview();
        }
        if (!m_resizeEvent && !m_resizeEventName.empty())
        {
            m_resizeEvent = CreateEventW(nullptr, FALSE, FALSE, m_resizeEventName.c_str());
        }
        if (!m_resizeEvent)
        {
            Logger::error(L"Failed to create resize event for {}", m_exeName);
        }
        else
        {
            if (m_rcParent.right != prc->right || m_rcParent.left != prc->left || m_rcParent.top != prc->top || m_rcParent.bottom != prc->bottom)
            {
                if (!SetEvent(m_resizeEvent))
                {
                    Logger::error(L"Failed to signal resize event for {}", m_exeName);
                }
            }
        }
        m_rcParent = *prc;
        hr = S_OK;
    }
    return hr;
}

IFACEMETHODIMP PreviewHandler::DoPreview()
{
    try
    {
        if (m_hwndParent == NULL || (m_rcParent.left == 0 && m_rcParent.top == 0 && m_rcParent.right == 0 && m_rcParent.bottom == 0))
        {
            // Postponing starting the preview handler; parent and position not yet initialized. Preview will be done after initialization.
            return S_OK;
        }
        Logger::info(L"Starting " + m_exeName);

        if (!m_resizeEvent && !m_resizeEventName.empty())
        {
            m_resizeEvent = CreateEventW(nullptr, FALSE, FALSE, m_resizeEventName.c_str());
        }

        std::wstring cmdLine{ L"\"" + m_filePath + L"\"" };
        cmdLine += L" ";
        std::wostringstream ss;
        ss << std::hex << reinterpret_cast<uintptr_t>(m_hwndParent);

        cmdLine += ss.str();
        cmdLine += L" ";
        cmdLine += std::to_wstring(m_rcParent.left);
        cmdLine += L" ";
        cmdLine += std::to_wstring(m_rcParent.right);
        cmdLine += L" ";
        cmdLine += std::to_wstring(m_rcParent.top);
        cmdLine += L" ";
        cmdLine += std::to_wstring(m_rcParent.bottom);
        std::wstring appPath = get_module_folderpath(g_hInst) + L"\\" + m_exeName;

        SHELLEXECUTEINFOW sei{ sizeof(sei) };
        sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        sei.lpFile = appPath.c_str();
        sei.lpParameters = cmdLine.c_str();
        sei.nShow = SW_SHOWDEFAULT;

        // Prevent leaking processes: preview is called multiple times when minimizing and restoring Explorer window.
        if (m_process)
        {
            TerminateProcess(m_process, 0);
            CloseHandle(m_process);
            m_process = nullptr;
        }

        if (ShellExecuteExW(&sei))
        {
            m_process = sei.hProcess;
        }
        else
        {
            Logger::error(L"Failed to launch {}. Win32 error: {}", m_exeName, GetLastError());
        }
    }
    catch (std::exception& e)
    {
        std::wstring errorMessage = std::wstring{ winrt::to_hstring(e.what()) };
        Logger::error(L"Failed to start {} Error: {}", m_exeName, errorMessage);
    }

    return S_OK;
}

IFACEMETHODIMP PreviewHandler::Unload()
{
    if (m_process)
    {
        Logger::info(L"Unload and terminate {}", m_exeName);
        TerminateProcess(m_process, 0);
        CloseHandle(m_process);
        m_process = nullptr;
    }

    if (m_resizeEvent)
    {
        CloseHandle(m_resizeEvent);
        m_resizeEvent = nullptr;
    }

    if (m_backgroundBrush)
    {
        if (m_hasPreviousBackgroundBrush && m_hwndParent && IsWindow(m_hwndParent))
        {
            SetClassLongPtrW(m_hwndParent, GCLP_HBRBACKGROUND, m_previousBackgroundBrush);
        }
        DeleteObject(m_backgroundBrush);
        m_backgroundBrush = nullptr;
        m_previousBackgroundBrush = 0;
        m_hasPreviousBackgroundBrush = false;
    }

    m_hwndParent = nullptr;
    return S_OK;
}

#pragma endregion

#pragma region IPreviewHandlerVisuals

IFACEMETHODIMP PreviewHandler::SetBackgroundColor(COLORREF /*color*/)
{
    if (!m_hwndParent || !IsWindow(m_hwndParent))
    {
        return S_OK;
    }

    HBRUSH newBrush = CreateSolidBrush(WindowsColors::is_dark_mode() ? RGB(0x1e, 0x1e, 0x1e) : RGB(0xff, 0xff, 0xff));
    if (!newBrush)
    {
        return E_OUTOFMEMORY;
    }

    const LONG_PTR prevBrush = SetClassLongPtrW(m_hwndParent, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(newBrush));
    if (!m_hasPreviousBackgroundBrush)
    {
        m_previousBackgroundBrush = prevBrush;
        m_hasPreviousBackgroundBrush = true;
    }

    if (m_backgroundBrush)
    {
        DeleteObject(m_backgroundBrush);
    }
    m_backgroundBrush = newBrush;
    return S_OK;
}

IFACEMETHODIMP PreviewHandler::SetFont(const LOGFONTW* /*plf*/)
{
    return S_OK;
}

IFACEMETHODIMP PreviewHandler::SetTextColor(COLORREF /*color*/)
{
    return S_OK;
}

#pragma endregion

#pragma region IOleWindow

IFACEMETHODIMP PreviewHandler::GetWindow(HWND* phwnd)
{
    HRESULT hr = E_INVALIDARG;
    if (phwnd)
    {
        *phwnd = m_hwndParent;
        hr = S_OK;
    }
    return hr;
}

IFACEMETHODIMP PreviewHandler::ContextSensitiveHelp(BOOL /*fEnterMode*/)
{
    return E_NOTIMPL;
}

#pragma endregion

#pragma region IObjectWithSite

IFACEMETHODIMP PreviewHandler::SetSite(IUnknown* punkSite)
{
    if (m_punkSite)
    {
        m_punkSite->Release();
        m_punkSite = nullptr;
    }
    return punkSite ? punkSite->QueryInterface(&m_punkSite) : S_OK;
}

IFACEMETHODIMP PreviewHandler::GetSite(REFIID riid, void** ppv)
{
    if (!ppv)
    {
        return E_POINTER;
    }

    *ppv = nullptr;
    return m_punkSite ? m_punkSite->QueryInterface(riid, ppv) : E_FAIL;
}

#pragma endregion
