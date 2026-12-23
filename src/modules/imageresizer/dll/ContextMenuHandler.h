#pragma once

#include "pch.h"
#include <common/Telemetry/EtwTrace/EtwTrace.h>
#include <atomic>

#define ID_RESIZE_PICTURES 0
#define RESIZE_PICTURES_VERBW L"resize"

// {51B4D7E5-7568-4234-B4BB-47FB3C016A69}
inline constexpr CLSID CLSID_ImageResizerContextMenuHandler = {
    0x51b4d7e5, 0x7568, 0x4234, { 0xb4, 0xbb, 0x47, 0xfb, 0x3c, 0x01, 0x6a, 0x69 }
};

class CContextMenuHandler final :
    public IShellExtInit,
    public IContextMenu,
    public IExplorerCommand
{
public:
    static HRESULT s_CreateInstance(_In_opt_ IUnknown* punkOuter, _In_ REFIID riid, _Outptr_ void** ppv);
    static void CleanupCachedIcon() noexcept;

    // IUnknown
    IFACEMETHODIMP QueryInterface(_In_ REFIID riid, _COM_Outptr_ void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    // IShellExtInit
    IFACEMETHODIMP Initialize(_In_opt_ PCIDLIST_ABSOLUTE pidlFolder, _In_opt_ IDataObject* pdtobj, _In_opt_ HKEY hkeyProgID) override;

    // IContextMenu
    IFACEMETHODIMP QueryContextMenu(_In_ HMENU hmenu, UINT indexMenu, UINT idCmdFirst, UINT idCmdLast, UINT uFlags) override;
    IFACEMETHODIMP GetCommandString(UINT_PTR idCmd, UINT uType, _In_opt_ UINT* pReserved, LPSTR pszName, UINT cchMax) override;
    IFACEMETHODIMP InvokeCommand(_In_ CMINVOKECOMMANDINFO* pici) override;

    // IExplorerCommand
    IFACEMETHODIMP GetTitle(_In_opt_ IShellItemArray* psiItemArray, _Outptr_result_nullonfailure_ LPWSTR* ppszName) override;
    IFACEMETHODIMP GetIcon(_In_opt_ IShellItemArray* psiItemArray, _Outptr_result_nullonfailure_ LPWSTR* ppszIcon) override;
    IFACEMETHODIMP GetToolTip(_In_opt_ IShellItemArray* psiItemArray, _Outptr_result_nullonfailure_ LPWSTR* ppszInfotip) override;
    IFACEMETHODIMP GetCanonicalName(_Out_ GUID* pguidCommandName) override;
    IFACEMETHODIMP GetState(_In_opt_ IShellItemArray* psiItemArray, BOOL fOkToBeSlow, _Out_ EXPCMDSTATE* pCmdState) override;
    IFACEMETHODIMP Invoke(_In_opt_ IShellItemArray* psiItemArray, _In_opt_ IBindCtx* pbc) override;
    IFACEMETHODIMP GetFlags(_Out_ EXPCMDFLAGS* pFlags) override;
    IFACEMETHODIMP EnumSubCommands(_COM_Outptr_ IEnumExplorerCommand** ppEnum) override;

private:
    CContextMenuHandler();
    ~CContextMenuHandler();

    void Uninitialize() noexcept;
    HRESULT ResizePictures(_In_opt_ CMINVOKECOMMANDINFO* pici, _In_opt_ IShellItemArray* psiItemArray);

    std::atomic<long> m_refCount{ 1 };
    PIDLIST_ABSOLUTE m_pidlFolder = nullptr;
    Microsoft::WRL::ComPtr<IDataObject> m_pdtobj;
    bool m_initializedEnabled = false;
    Shared::Trace::ETWTrace m_etwTrace{ L"ImageResizerExt" };
};
