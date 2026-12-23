#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <propsys.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include "ShellPreviewHost.h"

#include <algorithm>
#include <mutex>

using Microsoft::WRL::ComPtr;

namespace peek
{
    namespace
    {
        constexpr wchar_t kPreviewHostClass[] = L"PowerToys_Peek_ShellPreviewHost";
        constexpr wchar_t kPreviewHandlerIid[] = L"{8895b1c6-b41f-4c1c-a562-0d564250836f}";
        std::once_flag g_previewClassOnce;

        LRESULT CALLBACK PreviewHostWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            if (msg == WM_ERASEBKGND)
            {
                return 1;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        void EnsurePreviewHostClass() noexcept
        {
            std::call_once(g_previewClassOnce, [] {
                WNDCLASSEXW wc{};
                wc.cbSize = sizeof(wc);
                wc.lpfnWndProc = PreviewHostWndProc;
                wc.hInstance = GetModuleHandleW(nullptr);
                wc.lpszClassName = kPreviewHostClass;
                RegisterClassExW(&wc);
            });
        }

        bool QueryHandlerClsidForExtension(const std::wstring& ext, std::wstring& outClsid)
        {
            outClsid.clear();
            if (ext.empty())
            {
                return false;
            }
            wchar_t buf[128]{};
            DWORD cch = ARRAYSIZE(buf);
            if (SUCCEEDED(AssocQueryStringW(ASSOCF_INIT_DEFAULTTOSTAR, ASSOCSTR_SHELLEXTENSION, ext.c_str(), kPreviewHandlerIid, buf, &cch)) && buf[0] == L'{')
            {
                outClsid = buf;
                return true;
            }
            const std::wstring subKey = ext + L"\\ShellEx\\" + kPreviewHandlerIid;
            DWORD cb = sizeof(buf);
            if (RegGetValueW(HKEY_CLASSES_ROOT, subKey.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, buf, &cb) == ERROR_SUCCESS && buf[0] == L'{')
            {
                outClsid = buf;
                return true;
            }
            return false;
        }
    }

    struct ShellPreviewHost::Impl
    {
        HWND hwnd = nullptr;
        ComPtr<IPreviewHandler> handler;
        ComPtr<IStream> stream;
        std::wstring clsidText;
    };

    ShellPreviewHost::ShellPreviewHost()
        : m_impl(std::make_unique<Impl>())
    {
    }

    ShellPreviewHost::~ShellPreviewHost()
    {
        Shutdown();
    }

    bool ShellPreviewHost::Initialize(HWND parentHwnd) noexcept
    {
        if (m_impl->hwnd) return true;
        EnsurePreviewHostClass();
        m_impl->hwnd = CreateWindowExW(
            0,
            kPreviewHostClass,
            L"",
            WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
            0, 0, 1, 1,
            parentHwnd,
            nullptr,
            GetModuleHandleW(nullptr),
            nullptr);
        return m_impl->hwnd != nullptr;
    }

    void ShellPreviewHost::Shutdown() noexcept
    {
        Unload();
        if (m_impl->hwnd)
        {
            DestroyWindow(m_impl->hwnd);
            m_impl->hwnd = nullptr;
        }
    }

    bool ShellPreviewHost::TryOpen(const std::filesystem::path& path, const RECT& rc)
    {
        Unload();
        if (!m_impl->hwnd) return false;

        std::wstring clsidStr;
        if (!QueryHandlerClsidForExtension(path.extension().wstring(), clsidStr))
        {
            return false;
        }

        CLSID clsid{};
        if (FAILED(CLSIDFromString(clsidStr.c_str(), &clsid)))
        {
            return false;
        }

        ComPtr<IPreviewHandler> handler;
        if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&handler))) || !handler)
        {
            return false;
        }

        bool initialized = false;
        ComPtr<IInitializeWithStream> initStream;
        if (!initialized && SUCCEEDED(handler.As(&initStream)) && initStream)
        {
            ComPtr<IStream> stream;
            if (SUCCEEDED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_NONE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &stream)) && stream)
            {
                if (SUCCEEDED(initStream->Initialize(stream.Get(), STGM_READ)))
                {
                    m_impl->stream = stream;
                    initialized = true;
                }
            }
        }
        ComPtr<IInitializeWithFile> initFile;
        if (!initialized && SUCCEEDED(handler.As(&initFile)) && initFile)
        {
            if (SUCCEEDED(initFile->Initialize(path.c_str(), STGM_READ)))
            {
                initialized = true;
            }
        }
        ComPtr<IInitializeWithItem> initItem;
        if (!initialized && SUCCEEDED(handler.As(&initItem)) && initItem)
        {
            ComPtr<IShellItem> item;
            if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) && item)
            {
                if (SUCCEEDED(initItem->Initialize(item.Get(), STGM_READ)))
                {
                    initialized = true;
                }
            }
        }

        if (!initialized)
        {
            m_impl->stream.Reset();
            return false;
        }

        SetBounds(rc);
        RECT localRc{ 0, 0, std::max<LONG>(1, rc.right - rc.left), std::max<LONG>(1, rc.bottom - rc.top) };
        if (FAILED(handler->SetWindow(m_impl->hwnd, &localRc)))
        {
            handler->Unload();
            m_impl->stream.Reset();
            return false;
        }
        if (FAILED(handler->DoPreview()))
        {
            handler->Unload();
            m_impl->stream.Reset();
            return false;
        }
        m_impl->handler = handler;
        m_impl->clsidText = std::move(clsidStr);
        Show(true);
        return true;
    }

    void ShellPreviewHost::Unload() noexcept
    {
        Show(false);
        if (m_impl->handler)
        {
            m_impl->handler->Unload();
            m_impl->handler.Reset();
        }
        m_impl->stream.Reset();
        m_impl->clsidText.clear();
    }

    void ShellPreviewHost::SetBounds(const RECT& rc) noexcept
    {
        if (!m_impl->hwnd) return;
        const int w = std::max(1, static_cast<int>(rc.right - rc.left));
        const int h = std::max(1, static_cast<int>(rc.bottom - rc.top));
        SetWindowPos(m_impl->hwnd, HWND_TOP, rc.left, rc.top, w, h, SWP_NOACTIVATE);
        if (m_impl->handler)
        {
            RECT localRc{ 0, 0, w, h };
            m_impl->handler->SetRect(&localRc);
        }
    }

    void ShellPreviewHost::Show(bool visible) noexcept
    {
        if (!m_impl->hwnd) return;
        ShowWindow(m_impl->hwnd, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
    }

    bool ShellPreviewHost::IsActive() const noexcept
    {
        return m_impl->handler != nullptr;
    }

    std::wstring ShellPreviewHost::HandlerClsid() const
    {
        return m_impl->clsidText;
    }
}
