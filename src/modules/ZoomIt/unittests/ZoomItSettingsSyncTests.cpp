#include "CppUnitTest.h"

#include "ZoomItSettingsSync.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>

#include <map>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace zoomit_sync;

namespace ZoomItAnimationUnitTests
{
    TEST_CLASS(ZoomItSettingsSyncTests)
    {
    public:
        TEST_METHOD(EncodesModifiersAndUnassignedCorrectly)
        {
            Assert::AreEqual<uint32_t>(0U, EncodeZoomItHotkeyDword({ true, true, true, true, 0 }));
            Assert::AreEqual<uint32_t>((static_cast<uint32_t>(HOTKEYF_CONTROL) << 8) | '1', EncodeZoomItHotkeyDword({ false, true, false, false, '1' }));
            Assert::AreEqual<uint32_t>((static_cast<uint32_t>(HOTKEYF_CONTROL | HOTKEYF_SHIFT) << 8) | '6', EncodeZoomItHotkeyDword({ false, true, false, true, '6' }));
            Assert::AreEqual<uint32_t>((static_cast<uint32_t>(HOTKEYF_CONTROL | HOTKEYF_ALT) << 8) | '6', EncodeZoomItHotkeyDword({ false, true, true, false, '6' }));
            Assert::AreEqual<uint32_t>((static_cast<uint32_t>(HOTKEYF_EXT | HOTKEYF_CONTROL | HOTKEYF_ALT | HOTKEYF_SHIFT) << 8) | 'Z', EncodeZoomItHotkeyDword({ true, true, true, true, 'Z' }));
        }

        TEST_METHOD(ParsesWrappedAndBareHotkeysAndIgnoresUnknownKeys)
        {
            constexpr wchar_t kJson[] = LR"({
                "name": "ZoomIt",
                "properties": {
                    "ToggleKey": { "value": { "win": false, "ctrl": true, "alt": false, "shift": false, "code": 49 } },
                    "DrawToggleKey": { "win": false, "ctrl": true, "alt": true, "shift": false, "code": 50 },
                    "BreakTimerKey": { "value": { "win": false, "ctrl": false, "alt": false, "shift": false, "code": 0 } },
                    "SnipSaveToggleKey": { "value": { "win": true, "ctrl": false, "alt": false, "shift": true, "code": 54 } },
                    "UnknownKey": { "value": { "win": false, "ctrl": true, "alt": false, "shift": false, "code": 65 } },
                    "BadCode": { "value": { "win": false, "ctrl": true, "alt": false, "shift": false, "code": 999 } }
                }
            })";

            const auto parsed = ParseZoomItHotkeysFromJson(kJson);
            Assert::AreEqual(static_cast<size_t>(4), parsed.size());

            std::map<std::wstring, uint32_t> byName(parsed.begin(), parsed.end());
            Assert::AreEqual<uint32_t>((static_cast<uint32_t>(HOTKEYF_CONTROL) << 8) | '1', byName.at(L"ToggleKey"));
            Assert::AreEqual<uint32_t>((static_cast<uint32_t>(HOTKEYF_CONTROL | HOTKEYF_ALT) << 8) | '2', byName.at(L"DrawToggleKey"));
            Assert::AreEqual<uint32_t>(0U, byName.at(L"BreakTimerKey"));
            Assert::AreEqual<uint32_t>((static_cast<uint32_t>(HOTKEYF_EXT | HOTKEYF_SHIFT) << 8) | '6', byName.at(L"SnipSaveToggleKey"));
            Assert::IsTrue(byName.find(L"UnknownKey") == byName.end());
            Assert::IsTrue(byName.find(L"BadCode") == byName.end());
        }

        TEST_METHOD(SyncWritesDwordsToCustomRegistrySubkeyAndCleansUp)
        {
            const std::wstring subKey = L"Software\\Microsoft\\PowerToys\\UnitTests\\ZoomItSync_" + std::to_wstring(GetCurrentProcessId());
            RegDeleteTreeW(HKEY_CURRENT_USER, subKey.c_str());

            constexpr wchar_t kJson[] = LR"({"properties":{"ToggleKey":{"value":{"win":false,"ctrl":true,"alt":false,"shift":false,"code":49}},"MirrorToggleKey":{"win":false,"ctrl":true,"alt":true,"shift":false,"code":57}}})";
            const size_t count = SyncZoomItHotkeysJsonToRegistry(kJson, subKey.c_str());
            Assert::AreEqual(static_cast<size_t>(2), count);

            DWORD value = 0;
            DWORD size = sizeof(value);
            Assert::AreEqual<LSTATUS>(ERROR_SUCCESS, RegGetValueW(HKEY_CURRENT_USER, subKey.c_str(), L"ToggleKey", RRF_RT_REG_DWORD, nullptr, &value, &size));
            Assert::AreEqual<DWORD>((static_cast<DWORD>(HOTKEYF_CONTROL) << 8) | '1', value);

            size = sizeof(value);
            Assert::AreEqual<LSTATUS>(ERROR_SUCCESS, RegGetValueW(HKEY_CURRENT_USER, subKey.c_str(), L"MirrorToggleKey", RRF_RT_REG_DWORD, nullptr, &value, &size));
            Assert::AreEqual<DWORD>((static_cast<DWORD>(HOTKEYF_CONTROL | HOTKEYF_ALT) << 8) | '9', value);

            RegDeleteTreeW(HKEY_CURRENT_USER, subKey.c_str());
        }
    };
}
