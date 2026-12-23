#include "pch.h"
#include "dllmain.h"
#include "ContextMenuHandler.h"
#include "RuntimeRegistration.h"

#include <ImageResizerConstants.h>
#include <Settings.h>
#include <trace.h>

#include <common/SettingsAPI/settings_objects.h>
#include <common/logger/logger.h>
#include <common/utils/logger_helper.h>
#include <common/utils/package.h>
#include <common/utils/process_path.h>
#include <common/utils/resources.h>
#include <interface/powertoy_module_interface.h>

#include <atomic>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace
{
    std::atomic<DWORD> g_dwModuleRefCount{ 0 };
}

HINSTANCE g_hInst_imageResizer = nullptr;

void ModuleAddRef() noexcept
{
    ++g_dwModuleRefCount;
}

void ModuleRelease() noexcept
{
    --g_dwModuleRefCount;
}

class CImageResizerClassFactory final : public IClassFactory
{
public:
    explicit CImageResizerClassFactory(_In_ REFCLSID clsid) :
        m_clsid(clsid)
    {
        ModuleAddRef();
    }

    IFACEMETHODIMP QueryInterface(_In_ REFIID riid, _COM_Outptr_ void** ppv) override
    {
        static const QITAB qit[] = {
            QITABENT(CImageResizerClassFactory, IClassFactory),
            { nullptr, 0 }
        };
        return QISearch(this, qit, riid, ppv);
    }

    IFACEMETHODIMP_(ULONG) AddRef() override
    {
        return static_cast<ULONG>(++m_refCount);
    }

    IFACEMETHODIMP_(ULONG) Release() override
    {
        const long refCount = --m_refCount;
        if (refCount == 0)
        {
            delete this;
        }
        return static_cast<ULONG>(refCount);
    }

    IFACEMETHODIMP CreateInstance(_In_opt_ IUnknown* punkOuter, _In_ REFIID riid, _Outptr_ void** ppv) override
    {
        *ppv = nullptr;
        if (punkOuter != nullptr)
        {
            return CLASS_E_NOAGGREGATION;
        }
        if (m_clsid == CLSID_ImageResizerContextMenuHandler)
        {
            return CContextMenuHandler::s_CreateInstance(punkOuter, riid, ppv);
        }
        return CLASS_E_CLASSNOTAVAILABLE;
    }

    IFACEMETHODIMP LockServer(BOOL bLock) override
    {
        if (bLock)
        {
            ModuleAddRef();
        }
        else
        {
            ModuleRelease();
        }
        return S_OK;
    }

private:
    ~CImageResizerClassFactory()
    {
        ModuleRelease();
    }

    std::atomic<long> m_refCount{ 1 };
    CLSID m_clsid{};
};

extern "C" BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpReserved)
{
    switch (dwReason)
    {
    case DLL_PROCESS_ATTACH:
        g_hInst_imageResizer = hInstance;
        Trace::RegisterProvider();
        break;
    case DLL_PROCESS_DETACH:
        if (lpReserved == nullptr)
        {
            CContextMenuHandler::CleanupCachedIcon();
        }
        Trace::UnregisterProvider();
        break;
    }
    return TRUE;
}

STDAPI DllCanUnloadNow(void)
{
    return (g_dwModuleRefCount.load() == 0) ? S_OK : S_FALSE;
}

STDAPI DllGetClassObject(_In_ REFCLSID clsid, _In_ REFIID riid, _Outptr_ void** ppv)
{
    *ppv = nullptr;
    Microsoft::WRL::ComPtr<CImageResizerClassFactory> factory;
    factory.Attach(new (std::nothrow) CImageResizerClassFactory(clsid));
    if (!factory)
    {
        return E_OUTOFMEMORY;
    }
    return factory->QueryInterface(riid, ppv);
}

STDAPI DllRegisterServer()
{
    return S_OK;
}

STDAPI DllUnregisterServer()
{
    return S_OK;
}

STDAPI DllInstall(BOOL /*bInstall*/, _In_opt_ LPCWSTR /*pszCmdLine*/)
{
    return S_OK;
}

class ImageResizerModule final : public PowertoyModuleIface
{
public:
    ImageResizerModule()
    {
        app_name = GET_RESOURCE_STRING_FALLBACK(IDS_IMAGERESIZER, L"Image Resizer");
        app_key = ImageResizerConstants::ModuleKey;
        LoggerHelpers::init_logger(app_key, L"ModuleInterface", LogSettings::imageResizerLoggerName);
        m_enabled = CSettingsInstance().GetEnabled();
        UpdateRegistration(m_enabled);
    }

    void destroy() override
    {
        delete this;
    }

    const wchar_t* get_name() override
    {
        return app_name.c_str();
    }

    const wchar_t* get_key() override
    {
        return app_key.c_str();
    }

    powertoys_gpo::gpo_rule_configured_t gpo_policy_enabled_configuration() override
    {
        return powertoys_gpo::getConfiguredImageResizerEnabledValue();
    }

    bool get_config(wchar_t* buffer, int* buffer_size) override
    {
        HINSTANCE hinstance = reinterpret_cast<HINSTANCE>(&__ImageBase);
        PowerToysSettings::Settings settings(hinstance, get_name());
        settings.set_description(GET_RESOURCE_STRING_FALLBACK(IDS_SETTINGS_DESCRIPTION, L"A Windows Shell Extension for quickly resizing images."));
        return settings.serialize_to_buffer(buffer, buffer_size);
    }

    void call_custom_action(const wchar_t* /*action*/) override
    {
    }

    void set_config(const wchar_t* /*config*/) override
    {
    }

    void enable() override
    {
        m_enabled = true;
        Logger::info(L"Image Resizer enabled");
        UpdateWin11PackageRegistration(true);
        UpdateRegistration(true);
    }

    void disable() override
    {
        m_enabled = false;
        Logger::info(L"Image Resizer disabled");
        UpdateWin11PackageRegistration(false);
        UpdateRegistration(false);
    }

    bool is_enabled() override
    {
        return m_enabled;
    }

private:
    void UpdateRegistration(bool enabled)
    {
        if (enabled)
        {
#if defined(ENABLE_REGISTRATION) || defined(NDEBUG)
            ImageResizerRuntimeRegistration::EnsureRegistered();
            Logger::info(L"ImageResizer context menu registered");
#endif
        }
        else
        {
#if defined(ENABLE_REGISTRATION) || defined(NDEBUG)
            ImageResizerRuntimeRegistration::Unregister();
            Logger::info(L"ImageResizer context menu unregistered");
#endif
        }
    }

    void UpdateWin11PackageRegistration(bool shouldBeRegistered)
    {
        if (!package::IsWin11OrGreater())
        {
            return;
        }
        if (shouldBeRegistered)
        {
            const std::wstring path = get_module_folderpath(g_hInst_imageResizer);
            const std::wstring packageUri = path + L"\\ImageResizerContextMenuPackage.msix";
            if (!package::IsPackageRegisteredWithPowerToysVersion(ImageResizerConstants::ModulePackageDisplayName))
            {
                package::RegisterSparsePackage(path, packageUri);
            }
        }
        else
        {
            package::UnRegisterPackage(ImageResizerConstants::ModulePackageDisplayName);
        }
    }

    bool m_enabled = false;
    std::wstring app_name;
    std::wstring app_key;
};

extern "C" __declspec(dllexport) PowertoyModuleIface* __cdecl powertoy_create()
{
    return new ImageResizerModule();
}
