#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <ole2.h>
#include <exdisp.h>
#include <servprov.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <wil/resource.h>

#include "ExplorerSelection.h"

#include <cwctype>

using Microsoft::WRL::ComPtr;

namespace peek
{
    namespace
    {
        std::wstring GetClassNameString(HWND hwnd)
        {
            if (hwnd == nullptr) return {};
            wchar_t buf[128]{};
            const int n = GetClassNameW(hwnd, buf, ARRAYSIZE(buf));
            return (n > 0) ? std::wstring(buf, static_cast<size_t>(n)) : std::wstring();
        }

        bool IsDesktopWindowClass(HWND hwnd) noexcept
        {
            const std::wstring cls = GetClassNameString(hwnd);
            if (cls != L"Progman" && cls != L"WorkerW")
            {
                return false;
            }
            return FindWindowExW(hwnd, nullptr, L"SHELLDLL_DefView", nullptr) != nullptr;
        }

        bool IsExplorerFrameClass(HWND hwnd) noexcept
        {
            const std::wstring cls = GetClassNameString(hwnd);
            return cls == L"CabinetWClass" || cls == L"ExploreWClass";
        }

        HWND GetActiveExplorerTab(HWND topLevel) noexcept
        {
            // In Win11 tabbed Explorer, the active ShellTabWindowClass is typically the first/visible child.
            HWND child = FindWindowExW(topLevel, nullptr, L"ShellTabWindowClass", nullptr);
            while (child != nullptr)
            {
                if (IsWindowVisible(child))
                {
                    return child;
                }
                child = FindWindowExW(topLevel, child, L"ShellTabWindowClass", nullptr);
            }
            return nullptr;
        }

        bool PathFromShellItem(IShellItem* item, std::filesystem::path& outPath)
        {
            if (!item) return false;
            PWSTR raw = nullptr;
            if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw)) || raw == nullptr)
            {
                return false;
            }
            outPath = raw;
            CoTaskMemFree(raw);
            return !outPath.empty();
        }

        void ReadItemsFromFolderView(IFolderView* view, SelectionSnapshot& out)
        {
            if (!view) return;

            ComPtr<IShellItemArray> selected;
            if (FAILED(view->Items(SVGIO_SELECTION, IID_PPV_ARGS(&selected))) || !selected)
            {
                return;
            }

            DWORD selCount = 0;
            if (FAILED(selected->GetCount(&selCount)) || selCount == 0)
            {
                return;
            }

            if (selCount > 1)
            {
                for (DWORD i = 0; i < selCount; ++i)
                {
                    ComPtr<IShellItem> item;
                    if (SUCCEEDED(selected->GetItemAt(i, &item)))
                    {
                        std::filesystem::path p;
                        if (PathFromShellItem(item.Get(), p))
                        {
                            out.items.push_back(std::move(p));
                        }
                    }
                }
                out.activeIndex = 0;
                return;
            }

            // Single item selected: gather sibling view items so Left/Right cycles smoothly.
            std::filesystem::path activePath;
            ComPtr<IShellItem> activeItem;
            if (SUCCEEDED(selected->GetItemAt(0, &activeItem)))
            {
                PathFromShellItem(activeItem.Get(), activePath);
            }
            if (activePath.empty())
            {
                return;
            }

            ComPtr<IShellItemArray> allItems;
            if (SUCCEEDED(view->Items(SVGIO_ALLVIEW, IID_PPV_ARGS(&allItems))) && allItems)
            {
                DWORD total = 0;
                if (SUCCEEDED(allItems->GetCount(&total)) && total <= 5000)
                {
                    for (DWORD i = 0; i < total; ++i)
                    {
                        ComPtr<IShellItem> item;
                        if (SUCCEEDED(allItems->GetItemAt(i, &item)))
                        {
                            std::filesystem::path p;
                            if (PathFromShellItem(item.Get(), p))
                            {
                                if (p == activePath)
                                {
                                    out.activeIndex = out.items.size();
                                }
                                out.items.push_back(std::move(p));
                            }
                        }
                    }
                }
            }

            if (out.items.empty())
            {
                out.items.push_back(std::move(activePath));
                out.activeIndex = 0;
            }
        }

        void ReadFromBrowserDispatch(IDispatch* disp, SelectionSnapshot& out)
        {
            if (!disp) return;
            ComPtr<IServiceProvider> sp;
            if (FAILED(disp->QueryInterface(IID_PPV_ARGS(&sp))) || !sp) return;
            ComPtr<IShellBrowser> browser;
            if (FAILED(sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) || !browser) return;
            ComPtr<IShellView> shellView;
            if (FAILED(browser->QueryActiveShellView(&shellView)) || !shellView) return;
            ComPtr<IFolderView> folderView;
            if (FAILED(shellView.As(&folderView)) || !folderView) return;
            ReadItemsFromFolderView(folderView.Get(), out);
        }
    }

    bool IsTextInputFocused(HWND foreground) noexcept
    {
        if (foreground == nullptr)
        {
            return false;
        }
        const DWORD tid = GetWindowThreadProcessId(foreground, nullptr);
        if (tid == 0)
        {
            return false;
        }
        GUITHREADINFO info{};
        info.cbSize = sizeof(info);
        if (!GetGUIThreadInfo(tid, &info))
        {
            return false;
        }
        if (info.hwndFocus == nullptr)
        {
            return false;
        }
        const std::wstring cls = GetClassNameString(info.hwndFocus);
        if (cls == L"Edit" || cls == L"RichEdit" || cls == L"RichEdit20W" ||
            cls == L"RichEdit50W" || cls == L"RICHEDIT50W" || cls == L"ComboBox")
        {
            return true;
        }
        return (info.flags & GUI_CARETBLINKING) != 0 && cls != L"SysListView32" && cls != L"DirectUIHWND";
    }

    bool IsExplorerOrDesktopWindow(HWND hwnd) noexcept
    {
        return hwnd != nullptr && (IsDesktopWindowClass(hwnd) || IsExplorerFrameClass(hwnd));
    }

    SelectionSnapshot CaptureActiveSelection(HWND foreground)
    {
        SelectionSnapshot out;
        if (foreground == nullptr || IsTextInputFocused(foreground))
        {
            return out;
        }

        out.sourceHwnd = foreground;
        const bool isDesktop = IsDesktopWindowClass(foreground);
        const bool isExplorer = !isDesktop && IsExplorerFrameClass(foreground);
        if (!isDesktop && !isExplorer)
        {
            return out;
        }
        out.isDesktop = isDesktop;

        ComPtr<IShellWindows> shellWindows;
        if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&shellWindows))) || !shellWindows)
        {
            return out;
        }

        if (isDesktop)
        {
            VARIANT loc{};
            VariantInit(&loc);
            VARIANT empty{};
            VariantInit(&empty);
            long hwndOut = 0;
            ComPtr<IDispatch> disp;
            if (SUCCEEDED(shellWindows->FindWindowSW(&loc, &empty, SWC_DESKTOP, &hwndOut, SWFO_NEEDDISPATCH, &disp)) && disp)
            {
                ReadFromBrowserDispatch(disp.Get(), out);
            }
            return out;
        }

        const HWND activeTab = GetActiveExplorerTab(foreground);
        ComPtr<IUnknown> enumUnk;
        if (FAILED(shellWindows->_NewEnum(&enumUnk)) || !enumUnk)
        {
            return out;
        }
        ComPtr<IEnumVARIANT> enumVar;
        if (FAILED(enumUnk.As(&enumVar)) || !enumVar)
        {
            return out;
        }

        wil::unique_variant item;
        while (enumVar->Next(1, &item, nullptr) == S_OK)
        {
            if (item.vt == VT_DISPATCH && item.pdispVal != nullptr)
            {
                ComPtr<IWebBrowserApp> app;
                if (SUCCEEDED(item.pdispVal->QueryInterface(IID_PPV_ARGS(&app))) && app)
                {
                    SHANDLE_PTR hwndPtr = 0;
                    if (SUCCEEDED(app->get_HWND(&hwndPtr)) && reinterpret_cast<HWND>(hwndPtr) == foreground)
                    {
                        if (activeTab != nullptr)
                        {
                            ComPtr<IServiceProvider> sp;
                            ComPtr<IShellBrowser> browser;
                            HWND tabHwnd = nullptr;
                            if (SUCCEEDED(item.pdispVal->QueryInterface(IID_PPV_ARGS(&sp))) && sp &&
                                SUCCEEDED(sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) && browser &&
                                SUCCEEDED(browser->GetWindow(&tabHwnd)) && tabHwnd != nullptr && tabHwnd != activeTab)
                            {
                                // In Win11 multi-tab Explorer, match active tab HWND.
                                item.reset();
                                continue;
                            }
                        }
                        ReadFromBrowserDispatch(item.pdispVal, out);
                        if (!out.items.empty())
                        {
                            break;
                        }
                    }
                }
            }
            item.reset();
        }
        return out;
    }
}
