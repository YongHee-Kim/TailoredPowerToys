// dllmain.cpp : Defines the entry point for the DLL application.
#include "pch.h"
#include "ClassFactory.h"
#include <common/interop/shared_constants.h>
#include <filesystem>
#include <common/SettingsAPI/settings_helpers.h>
#include <common/logger/logger_settings.h>

HINSTANCE g_hInst = NULL;
long g_cDllRef = 0;

// {60789D87-9C3C-44AF-B18C-3DE2C2820ED3}
static const GUID CLSID_MarkdownPreviewHandler = { 0x60789d87, 0x9c3c, 0x44af, { 0xb1, 0x8c, 0x3d, 0xe2, 0xc2, 0x82, 0xe, 0xd3 } };

// {A5A41CC7-02CB-41D4-8C9B-9087040D6098}
static const GUID CLSID_PdfPreviewHandler = { 0xa5a41cc7, 0x2cb, 0x41d4, { 0x8c, 0x9b, 0x90, 0x87, 0x4, 0xd, 0x60, 0x98 } };

// {FCDD4EED-41AA-492F-8A84-31A1546226E0}
static const GUID CLSID_SvgPreviewHandler = { 0xfcdd4eed, 0x41aa, 0x492f, { 0x8a, 0x84, 0x31, 0xa1, 0x54, 0x62, 0x26, 0xe0 } };

// {D8BB9942-93BD-412D-87E4-33FAB214DC1A}
static const GUID CLSID_PdfThumbnailProvider = { 0xd8bb9942, 0x93bd, 0x412d, { 0x87, 0xe4, 0x33, 0xfa, 0xb2, 0x14, 0xdc, 0x1a } };

// {10144713-1526-46C9-88DA-1FB52807A9FF}
static const GUID CLSID_SvgThumbnailProvider = { 0x10144713, 0x1526, 0x46c9, { 0x88, 0xda, 0x1f, 0xb5, 0x28, 0x7, 0xa9, 0xff } };

BOOL APIENTRY DllMain(HMODULE hModule,
                      DWORD ul_reason_for_call,
                      LPVOID /*lpReserved*/)
{
    switch (ul_reason_for_call)
    {
    case DLL_PROCESS_ATTACH:
        g_hInst = hModule;
        DisableThreadLibraryCalls(hModule);
        break;
    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
    case DLL_PROCESS_DETACH:
        break;
    }
    return TRUE;
}

//
//   FUNCTION: DllGetClassObject
//
//   PURPOSE: Create the class factory and query to the specific interface.
//
//   PARAMETERS:
//   * rclsid - The CLSID that will associate the correct data and code.
//   * riid - A reference to the identifier of the interface that the caller
//     is to use to communicate with the class object.
//   * ppv - The address of a pointer variable that receives the interface
//     pointer requested in riid. Upon successful return, *ppv contains the
//     requested interface pointer. If an error occurs, the interface pointer
//     is NULL.
//
STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv)
{
    HRESULT hr = E_OUTOFMEMORY;

    std::filesystem::path logFilePath(PTSettingsHelper::get_local_low_folder_location());

    ClassFactory* pClassFactory = nullptr;

    if (IsEqualCLSID(CLSID_MarkdownPreviewHandler, rclsid))
    {
        logFilePath.append(LogSettings::mdPrevLogPath);
        pClassFactory = new (std::nothrow) ClassFactory(LogSettings::mdPrevLoggerName, logFilePath.wstring(), CommonSharedConstants::MARKDOWN_PREVIEW_RESIZE_EVENT, L"PowerToys.MarkdownPreviewHandler.exe");
    }
    else if (IsEqualCLSID(CLSID_PdfPreviewHandler, rclsid))
    {
        logFilePath.append(LogSettings::pdfPrevLogPath);
        pClassFactory = new (std::nothrow) ClassFactory(LogSettings::pdfPrevLoggerName, logFilePath.wstring(), CommonSharedConstants::PDF_PREVIEW_RESIZE_EVENT, L"PowerToys.PdfPreviewHandler.exe");
    }
    else if (IsEqualCLSID(CLSID_SvgPreviewHandler, rclsid))
    {
        logFilePath.append(LogSettings::svgPrevLogPath);
        pClassFactory = new (std::nothrow) ClassFactory(LogSettings::svgPrevLoggerName, logFilePath.wstring(), CommonSharedConstants::SVG_PREVIEW_RESIZE_EVENT, L"PowerToys.SvgPreviewHandler.exe");
    }
    else if (IsEqualCLSID(CLSID_PdfThumbnailProvider, rclsid))
    {
        logFilePath.append(LogSettings::pdfThumbLogPath);
        pClassFactory = new (std::nothrow) ClassFactory(LogSettings::pdfThumbLoggerName, logFilePath.wstring(), L"PowerToys.PdfThumbnailProvider.exe", L"PdfThumbnail-Temp", L".pdf");
    }
    else if (IsEqualCLSID(CLSID_SvgThumbnailProvider, rclsid))
    {
        logFilePath.append(LogSettings::svgThumbLogPath);
        pClassFactory = new (std::nothrow) ClassFactory(LogSettings::svgThumbLoggerName, logFilePath.wstring(), L"PowerToys.SvgThumbnailProvider.exe", L"SvgThumbnail-Temp", L".svg");
    }
    else
    {
        hr = CLASS_E_CLASSNOTAVAILABLE;
    }

    if (pClassFactory)
    {
        hr = pClassFactory->QueryInterface(riid, ppv);
        pClassFactory->Release();
    }

    return hr;
}

//
//   FUNCTION: DllCanUnloadNow
//
//   PURPOSE: Check if we can unload the component from the memory.
//
//   NOTE: The component can be unloaded from the memory when its reference
//   count is zero (i.e. nobody is still using the component).
//
STDAPI DllCanUnloadNow(void)
{
    return g_cDllRef > 0 ? S_FALSE : S_OK;
}
