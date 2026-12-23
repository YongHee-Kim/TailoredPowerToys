// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "pch.h"
#include "CppUnitTest.h"

#include <string>
#include <vector>

#include "../settings_ipc_copydata.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace RunnerUnitTests
{
    TEST_CLASS (SettingsCopyDataTests)
    {
    public:
        TEST_METHOD (ValidPayloadWithoutTrailingNullIsAccepted)
        {
            std::wstring expected = LR"({"powertoys":{"FancyZones":{}}})";
            COPYDATASTRUCT cds{};
            cds.dwData = SettingsIpcCopyData::kMagic;
            cds.cbData = static_cast<DWORD>(expected.size() * sizeof(wchar_t));
            cds.lpData = expected.data();

            std::wstring payload;
            Assert::IsTrue(SettingsIpcCopyData::TryExtractCopyDataPayload(&cds, payload));
            Assert::AreEqual(expected, payload);
        }

        TEST_METHOD (ValidPayloadWithSingleTrailingNullIsAcceptedAndStripped)
        {
            const std::wstring expected = LR"({"module_status":{"Awake":true}})";
            std::wstring withNull = expected;
            withNull.push_back(L'\0');

            COPYDATASTRUCT cds{};
            cds.dwData = SettingsIpcCopyData::kMagic;
            cds.cbData = static_cast<DWORD>(withNull.size() * sizeof(wchar_t));
            cds.lpData = withNull.data();

            std::wstring payload;
            Assert::IsTrue(SettingsIpcCopyData::TryExtractCopyDataPayload(&cds, payload));
            Assert::AreEqual(expected, payload);
        }

        TEST_METHOD (ValidPayloadAtMaxBytesBoundaryIsAccepted)
        {
            const size_t charCount = SettingsIpcCopyData::kMaxBytes / sizeof(wchar_t);
            std::wstring expected(charCount, L'a');

            COPYDATASTRUCT cds{};
            cds.dwData = SettingsIpcCopyData::kMagic;
            cds.cbData = SettingsIpcCopyData::kMaxBytes;
            cds.lpData = expected.data();

            std::wstring payload;
            Assert::IsTrue(SettingsIpcCopyData::TryExtractCopyDataPayload(&cds, payload));
            Assert::AreEqual(expected.size(), payload.size());
        }

        TEST_METHOD (WrongMagicIsRejectedAndClearsOutput)
        {
            std::wstring json = L"{}";
            COPYDATASTRUCT cds{};
            cds.dwData = SettingsIpcCopyData::kMagic + 1;
            cds.cbData = static_cast<DWORD>(json.size() * sizeof(wchar_t));
            cds.lpData = json.data();

            std::wstring payload = L"stale";
            Assert::IsFalse(SettingsIpcCopyData::TryExtractCopyDataPayload(&cds, payload));
            Assert::IsTrue(payload.empty());
        }

        TEST_METHOD (NullCdsIsRejected)
        {
            std::wstring payload = L"stale";
            Assert::IsFalse(SettingsIpcCopyData::TryExtractCopyDataPayload(nullptr, payload));
            Assert::IsTrue(payload.empty());
        }

        TEST_METHOD (NullLpDataIsRejected)
        {
            COPYDATASTRUCT cds{};
            cds.dwData = SettingsIpcCopyData::kMagic;
            cds.cbData = sizeof(wchar_t);
            cds.lpData = nullptr;

            std::wstring payload;
            Assert::IsFalse(SettingsIpcCopyData::TryExtractCopyDataPayload(&cds, payload));
        }

        TEST_METHOD (ZeroCbDataIsRejected)
        {
            wchar_t ch = L'{';
            COPYDATASTRUCT cds{};
            cds.dwData = SettingsIpcCopyData::kMagic;
            cds.cbData = 0;
            cds.lpData = &ch;

            std::wstring payload;
            Assert::IsFalse(SettingsIpcCopyData::TryExtractCopyDataPayload(&cds, payload));
        }

        TEST_METHOD (OddCbDataIsRejected)
        {
            std::wstring json = L"{}";
            COPYDATASTRUCT cds{};
            cds.dwData = SettingsIpcCopyData::kMagic;
            cds.cbData = 3;
            cds.lpData = json.data();

            std::wstring payload;
            Assert::IsFalse(SettingsIpcCopyData::TryExtractCopyDataPayload(&cds, payload));
        }

        TEST_METHOD (OversizedCbDataIsRejected)
        {
            std::vector<wchar_t> oversized((SettingsIpcCopyData::kMaxBytes / sizeof(wchar_t)) + 1, L'x');
            COPYDATASTRUCT cds{};
            cds.dwData = SettingsIpcCopyData::kMagic;
            cds.cbData = SettingsIpcCopyData::kMaxBytes + sizeof(wchar_t);
            cds.lpData = oversized.data();

            std::wstring payload;
            Assert::IsFalse(SettingsIpcCopyData::TryExtractCopyDataPayload(&cds, payload));
        }

        TEST_METHOD (SingleNullPayloadIsRejected)
        {
            wchar_t nul = L'\0';
            COPYDATASTRUCT cds{};
            cds.dwData = SettingsIpcCopyData::kMagic;
            cds.cbData = sizeof(wchar_t);
            cds.lpData = &nul;

            std::wstring payload;
            Assert::IsFalse(SettingsIpcCopyData::TryExtractCopyDataPayload(&cds, payload));
        }

        TEST_METHOD (EmbeddedNullAndDoubleTrailingNullAreRejected)
        {
            {
                wchar_t embedded[] = { L'{', L'\0', L'}' };
                COPYDATASTRUCT cds{};
                cds.dwData = SettingsIpcCopyData::kMagic;
                cds.cbData = sizeof(embedded);
                cds.lpData = embedded;

                std::wstring payload;
                Assert::IsFalse(SettingsIpcCopyData::TryExtractCopyDataPayload(&cds, payload));
            }
            {
                wchar_t doubleNull[] = { L'{', L'}', L'\0', L'\0' };
                COPYDATASTRUCT cds{};
                cds.dwData = SettingsIpcCopyData::kMagic;
                cds.cbData = sizeof(doubleNull);
                cds.lpData = doubleNull;

                std::wstring payload;
                Assert::IsFalse(SettingsIpcCopyData::TryExtractCopyDataPayload(&cds, payload));
            }
        }

        TEST_METHOD (AllowedSenderImagePathAcceptsValidVariants)
        {
            Assert::IsTrue(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(C:\Program Files\PowerToys\PowerToys.Settings.exe)",
                LR"(C:\Program Files\PowerToys)"));

            Assert::IsTrue(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(c:\program files\powertoys\powertoys.settings.exe)",
                LR"(C:\Program Files\PowerToys)"));

            Assert::IsTrue(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(C:\Program Files\PowerToys\PowerToys.Settings.exe)",
                LR"(C:\Program Files\PowerToys\)"));

            Assert::IsTrue(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(C:\Program Files\PowerToys\PowerToys.Settings.exe)",
                LR"(C:\Program Files\PowerToys\\\)"));

            Assert::IsTrue(SettingsIpcCopyData::IsAllowedSenderImagePath(
                L"C:/Program Files/PowerToys/PowerToys.Settings.exe",
                L"C:/Program Files/PowerToys/"));

            Assert::IsTrue(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(C:\PowerToys.Settings.exe)",
                LR"(C:\)"));

            Assert::IsTrue(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(C:\Program Files\PowerToys\PowerToys.MouseWithoutBorders.exe)",
                LR"(C:\Program Files\PowerToys)"));
        }

        TEST_METHOD (AllowedSenderImagePathRejectsInvalidPaths)
        {
            constexpr std::wstring_view runnerDir = LR"(C:\Program Files\PowerToys)";

            Assert::IsFalse(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(C:\Program Files\PowerToys\notepad.exe)", runnerDir));

            Assert::IsFalse(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(C:\Program Files\PowerToys\PowerToys.Settings2.exe)", runnerDir));

            Assert::IsFalse(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(C:\Other\PowerToys.Settings.exe)", runnerDir));

            Assert::IsFalse(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(C:\Other\PowerToys.MouseWithoutBorders.exe)", runnerDir));

            Assert::IsFalse(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(C:\Program Files\PowerToys2\PowerToys.Settings.exe)", runnerDir));

            Assert::IsFalse(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(C:\Program Files\PowerToys\..\Other\PowerToys.Settings.exe)", runnerDir));

            Assert::IsFalse(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(PowerToys.Settings.exe)", runnerDir));

            Assert::IsFalse(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(PowerToys\PowerToys.Settings.exe)", runnerDir));

            Assert::IsFalse(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(C:\Program Files\PowerToys\PowerToys.Settings.exe)", L"PowerToys"));

            Assert::IsFalse(SettingsIpcCopyData::IsAllowedSenderImagePath(L"", runnerDir));
            Assert::IsFalse(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(C:\Program Files\PowerToys\PowerToys.Settings.exe)", L""));

            Assert::IsFalse(SettingsIpcCopyData::IsAllowedSenderImagePath(
                LR"(C:\Program Files\PowerToys\PowerToys.Settings.exe\)", runnerDir));
        }

        TEST_METHOD (AuthorizedSettingsSenderRejectsNullWindow)
        {
            Assert::IsFalse(SettingsIpcCopyData::IsAuthorizedSettingsSender(
                nullptr,
                LR"(C:\Program Files\PowerToys)"));
        }
    };
}
