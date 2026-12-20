// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "WmiController.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <WbemIdl.h>
#include <ObjBase.h>
#include <OleAuto.h>
#include <wil/com.h>
#include <wil/resource.h>

#include <common/logger/logger.h>

#include <algorithm>
#include <cwchar>

namespace PowerDisplayCore
{
    namespace
    {
        class ScopedComInit
        {
        public:
            ScopedComInit() noexcept
            {
                const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                m_shouldUninitialize = (hr == S_OK || hr == S_FALSE);
                m_usable = m_shouldUninitialize || (hr == RPC_E_CHANGED_MODE);
            }

            ~ScopedComInit() noexcept
            {
                if (m_shouldUninitialize)
                {
                    CoUninitialize();
                }
            }

            ScopedComInit(const ScopedComInit&) = delete;
            ScopedComInit& operator=(const ScopedComInit&) = delete;

            bool IsUsable() const noexcept { return m_usable; }

        private:
            bool m_shouldUninitialize = false;
            bool m_usable = false;
        };

        wil::com_ptr<IWbemServices> ConnectRootWmi() noexcept
        {
            wil::com_ptr<IWbemLocator> locator;
            HRESULT hr = CoCreateInstance(
                CLSID_WbemLocator,
                nullptr,
                CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(locator.put()));
            if (FAILED(hr) || !locator)
            {
                return nullptr;
            }

            wil::unique_bstr ns(SysAllocString(L"ROOT\\WMI"));
            if (!ns)
            {
                return nullptr;
            }

            wil::com_ptr<IWbemServices> services;
            hr = locator->ConnectServer(
                ns.get(),
                nullptr,
                nullptr,
                nullptr,
                0,
                nullptr,
                nullptr,
                services.put());
            if (FAILED(hr) || !services)
            {
                return nullptr;
            }

            hr = CoSetProxyBlanket(
                services.get(),
                RPC_C_AUTHN_WINNT,
                RPC_C_AUTHZ_NONE,
                nullptr,
                RPC_C_AUTHN_LEVEL_CALL,
                RPC_C_IMP_LEVEL_IMPERSONATE,
                nullptr,
                EOAC_NONE);
            if (FAILED(hr))
            {
                Logger::debug("PowerDisplay WMI: CoSetProxyBlanket returned 0x{:08X}", static_cast<unsigned int>(hr));
            }

            return services;
        }

        bool InstanceMatches(const std::wstring& actual, const std::wstring& requested) noexcept
        {
            if (requested.empty())
            {
                return true;
            }
            return _wcsicmp(actual.c_str(), requested.c_str()) == 0;
        }

        std::wstring ReadBstrProperty(IWbemClassObject* obj, const wchar_t* name)
        {
            wil::unique_variant value;
            if (obj == nullptr || FAILED(obj->Get(name, 0, value.addressof(), nullptr, nullptr)))
            {
                return {};
            }
            if (V_VT(&value) != VT_BSTR || V_BSTR(&value) == nullptr)
            {
                return {};
            }
            return std::wstring{ V_BSTR(&value) };
        }
    }

    std::vector<WmiBrightnessInfo> WmiController::QueryBrightness()
    {
        std::vector<WmiBrightnessInfo> results;
        ScopedComInit com;
        if (!com.IsUsable())
        {
            return results;
        }

        auto services = ConnectRootWmi();
        if (!services)
        {
            return results;
        }

        wil::unique_bstr lang(SysAllocString(L"WQL"));
        wil::unique_bstr query(SysAllocString(L"SELECT InstanceName, CurrentBrightness, Level FROM WmiMonitorBrightness"));
        if (!lang || !query)
        {
            return results;
        }

        wil::com_ptr<IEnumWbemClassObject> enumerator;
        const HRESULT hr = services->ExecQuery(
            lang.get(),
            query.get(),
            WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
            nullptr,
            enumerator.put());
        if (FAILED(hr) || !enumerator)
        {
            return results;
        }

        while (true)
        {
            wil::com_ptr<IWbemClassObject> obj;
            ULONG returned = 0;
            const HRESULT nextHr = enumerator->Next(WBEM_INFINITE, 1, obj.put(), &returned);
            if (FAILED(nextHr) || returned == 0 || !obj)
            {
                break;
            }

            WmiBrightnessInfo info;
            info.instanceName = ReadBstrProperty(obj.get(), L"InstanceName");

            wil::unique_variant currentVar;
            if (SUCCEEDED(obj->Get(L"CurrentBrightness", 0, currentVar.addressof(), nullptr, nullptr)))
            {
                if (V_VT(&currentVar) == VT_UI1)
                {
                    info.currentBrightness = V_UI1(&currentVar);
                }
                else if (V_VT(&currentVar) == VT_I4)
                {
                    info.currentBrightness = static_cast<uint8_t>(std::clamp(V_I4(&currentVar), 0L, 100L));
                }
            }

            wil::unique_variant levelVar;
            if (SUCCEEDED(obj->Get(L"Level", 0, levelVar.addressof(), nullptr, nullptr)) &&
                (V_VT(&levelVar) == (VT_ARRAY | VT_UI1)) &&
                V_ARRAY(&levelVar) != nullptr)
            {
                SAFEARRAY* sa = V_ARRAY(&levelVar);
                LONG lbound = 0;
                LONG ubound = -1;
                if (SUCCEEDED(SafeArrayGetLBound(sa, 1, &lbound)) &&
                    SUCCEEDED(SafeArrayGetUBound(sa, 1, &ubound)) &&
                    ubound >= lbound)
                {
                    const auto count = static_cast<size_t>(static_cast<int64_t>(ubound) - static_cast<int64_t>(lbound) + 1);
                    uint8_t* data = nullptr;
                    if (SUCCEEDED(SafeArrayAccessData(sa, reinterpret_cast<void**>(&data))) && data != nullptr)
                    {
                        info.levels.assign(data, data + count);
                        SafeArrayUnaccessData(sa);
                    }
                }
            }

            results.push_back(std::move(info));
        }

        return results;
    }

    std::optional<uint8_t> WmiController::GetBrightness(const std::wstring& instanceName)
    {
        const auto monitors = QueryBrightness();
        for (const auto& monitor : monitors)
        {
            if (InstanceMatches(monitor.instanceName, instanceName))
            {
                return monitor.currentBrightness;
            }
        }
        return std::nullopt;
    }

    bool WmiController::SetBrightness(uint8_t level, const std::wstring& instanceName)
    {
        ScopedComInit com;
        if (!com.IsUsable())
        {
            return false;
        }

        auto services = ConnectRootWmi();
        if (!services)
        {
            return false;
        }

        wil::unique_bstr className(SysAllocString(L"WmiMonitorBrightnessMethods"));
        wil::unique_bstr methodName(SysAllocString(L"WmiSetBrightness"));
        wil::unique_bstr lang(SysAllocString(L"WQL"));
        wil::unique_bstr query(SysAllocString(L"SELECT InstanceName, __PATH FROM WmiMonitorBrightnessMethods"));
        if (!className || !methodName || !lang || !query)
        {
            return false;
        }

        wil::com_ptr<IWbemClassObject> methodClass;
        if (FAILED(services->GetObject(className.get(), 0, nullptr, methodClass.put(), nullptr)) || !methodClass)
        {
            return false;
        }

        wil::com_ptr<IWbemClassObject> inParamsDef;
        if (FAILED(methodClass->GetMethod(methodName.get(), 0, inParamsDef.put(), nullptr)) || !inParamsDef)
        {
            return false;
        }

        wil::com_ptr<IEnumWbemClassObject> enumerator;
        if (FAILED(services->ExecQuery(
                lang.get(),
                query.get(),
                WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                nullptr,
                enumerator.put())) ||
            !enumerator)
        {
            return false;
        }

        const uint8_t clampedLevel = std::min<uint8_t>(level, 100);
        bool succeeded = false;

        while (true)
        {
            wil::com_ptr<IWbemClassObject> obj;
            ULONG returned = 0;
            const HRESULT nextHr = enumerator->Next(WBEM_INFINITE, 1, obj.put(), &returned);
            if (FAILED(nextHr) || returned == 0 || !obj)
            {
                break;
            }

            const std::wstring currentInstance = ReadBstrProperty(obj.get(), L"InstanceName");
            if (!InstanceMatches(currentInstance, instanceName))
            {
                continue;
            }

            wil::unique_variant pathVar;
            if (FAILED(obj->Get(L"__PATH", 0, pathVar.addressof(), nullptr, nullptr)) ||
                V_VT(&pathVar) != VT_BSTR ||
                V_BSTR(&pathVar) == nullptr)
            {
                continue;
            }

            wil::com_ptr<IWbemClassObject> inParams;
            if (FAILED(inParamsDef->SpawnInstance(0, inParams.put())) || !inParams)
            {
                continue;
            }

            VARIANT timeoutVar{};
            VariantInit(&timeoutVar);
            V_VT(&timeoutVar) = VT_I4;
            V_I4(&timeoutVar) = 0;
            const HRESULT timeoutHr = inParams->Put(L"Timeout", 0, &timeoutVar, 0);

            VARIANT brightnessVar{};
            VariantInit(&brightnessVar);
            V_VT(&brightnessVar) = VT_UI1;
            V_UI1(&brightnessVar) = clampedLevel;
            const HRESULT brightnessHr = inParams->Put(L"Brightness", 0, &brightnessVar, 0);

            if (SUCCEEDED(timeoutHr) && SUCCEEDED(brightnessHr))
            {
                wil::com_ptr<IWbemClassObject> outParams;
                const HRESULT execHr = services->ExecMethod(
                    V_BSTR(&pathVar),
                    methodName.get(),
                    0,
                    nullptr,
                    inParams.get(),
                    outParams.put(),
                    nullptr);
                if (SUCCEEDED(execHr))
                {
                    succeeded = true;
                    break;
                }
                Logger::debug("PowerDisplay WMI: WmiSetBrightness failed with 0x{:08X}", static_cast<unsigned int>(execHr));
            }
        }

        return succeeded;
    }
}
