#include "pch.h"
#include "AwakeLogic.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace AwakeLogic;

namespace AwakeUnitTests
{
    TEST_CLASS(ComputeAwakeStateTests)
    {
    public:
        TEST_METHOD(PassiveAlwaysReturnsContinuousOnly)
        {
            const EXECUTION_STATE expected = ES_CONTINUOUS;
            Assert::AreEqual(expected, ComputeAwakeState(AwakeMode::PASSIVE, false, false, false));
            Assert::AreEqual(expected, ComputeAwakeState(AwakeMode::PASSIVE, true, false, false));
            Assert::AreEqual(expected, ComputeAwakeState(AwakeMode::PASSIVE, true, true, false));
            Assert::AreEqual(expected, ComputeAwakeState(AwakeMode::PASSIVE, true, true, true));
        }

        TEST_METHOD(ActiveModesRespectDisplayAndLockFlags)
        {
            const AwakeMode activeModes[] = {
                AwakeMode::INDEFINITE,
                AwakeMode::TIMED,
                AwakeMode::EXPIRABLE
            };
            const EXECUTION_STATE systemOnly = ES_CONTINUOUS | ES_SYSTEM_REQUIRED;
            const EXECUTION_STATE systemAndDisplay = ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED;

            for (AwakeMode mode : activeModes)
            {
                Assert::AreEqual(systemOnly, ComputeAwakeState(mode, false, false, false));
                Assert::AreEqual(systemOnly, ComputeAwakeState(mode, false, false, true));
                Assert::AreEqual(systemOnly, ComputeAwakeState(mode, false, true, false));
                Assert::AreEqual(systemOnly, ComputeAwakeState(mode, false, true, true));

                Assert::AreEqual(systemAndDisplay, ComputeAwakeState(mode, true, false, false));
                Assert::AreEqual(systemAndDisplay, ComputeAwakeState(mode, true, false, true));
                Assert::AreEqual(systemAndDisplay, ComputeAwakeState(mode, true, true, false));
                Assert::AreEqual(systemOnly, ComputeAwakeState(mode, true, true, true));
            }
        }

        TEST_METHOD(InvalidModeFallsBackToContinuousOnly)
        {
            const auto invalidMode = static_cast<AwakeMode>(99);
            Assert::AreEqual(static_cast<EXECUTION_STATE>(ES_CONTINUOUS), ComputeAwakeState(invalidMode, true, false, false));
        }
    };

    TEST_CLASS(SettingsJsonTests)
    {
    public:
        TEST_METHOD(MissingEmptyAndMalformedReturnDefaults)
        {
            const std::wstring badInputs[] = {
                L"",
                L"   \r\n\t  ",
                L"not json",
                L"{",
                L"[]",
                L"{\"name\":\"Awake\",\"version\":\"1.0\"}",
                L"{\"name\":\"Awake\",\"properties\":42}",
                L"{\"name\":\"Awake\",\"properties\":{}} trailing",
                L"{\"name\":\"Awake\",\"properties\":{\"keepDisplayOn\":true,}}"
            };

            for (const auto& input : badInputs)
            {
                const AwakeSettings s = ParseAwakeSettingsJson(input);
                Assert::IsFalse(s.keepDisplayOn);
                Assert::IsTrue(s.allowDisplayOffWhileLocked);
                Assert::AreEqual(static_cast<int>(AwakeMode::PASSIVE), static_cast<int>(s.mode));
                Assert::AreEqual(0U, s.intervalHours);
                Assert::AreEqual(1U, s.intervalMinutes);
                Assert::IsTrue(s.customTrayTimes.empty());
                Assert::IsTrue(ParseIso8601ToUnixSeconds(s.expirationDateTime).has_value());
            }
        }

        TEST_METHOD(ParsesIntegerModesZeroThroughThree)
        {
            for (int m = 0; m <= 3; ++m)
            {
                const std::wstring json = L"{\"properties\":{\"mode\":" + std::to_wstring(m) + L"}}";
                const AwakeSettings s = ParseAwakeSettingsJson(json);
                Assert::AreEqual(m, static_cast<int>(s.mode));
            }

            const std::wstring invalidModes[] = {
                L"{\"properties\":{\"mode\":-1}}",
                L"{\"properties\":{\"mode\":4}}",
                L"{\"properties\":{\"mode\":1.5}}",
                L"{\"properties\":{\"mode\":\"UNKNOWN\"}}",
                L"{\"properties\":{\"mode\":true}}"
            };
            for (const auto& json : invalidModes)
            {
                const AwakeSettings s = ParseAwakeSettingsJson(json);
                Assert::AreEqual(static_cast<int>(AwakeMode::PASSIVE), static_cast<int>(s.mode));
            }
        }

        TEST_METHOD(ParsesCaseInsensitiveStringModes)
        {
            Assert::AreEqual(static_cast<int>(AwakeMode::PASSIVE), static_cast<int>(ParseAwakeSettingsJson(L"{\"properties\":{\"mode\":\"passive\"}}").mode));
            Assert::AreEqual(static_cast<int>(AwakeMode::INDEFINITE), static_cast<int>(ParseAwakeSettingsJson(L"{\"properties\":{\"mode\":\"INDEFINITE\"}}").mode));
            Assert::AreEqual(static_cast<int>(AwakeMode::TIMED), static_cast<int>(ParseAwakeSettingsJson(L"{\"properties\":{\"mode\":\"TiMeD\"}}").mode));
            Assert::AreEqual(static_cast<int>(AwakeMode::EXPIRABLE), static_cast<int>(ParseAwakeSettingsJson(L"{\"properties\":{\"mode\":\"Expirable\"}}").mode));
        }

        TEST_METHOD(HandlesBoundsAndCustomTrayTimes)
        {
            const std::wstring json = LR"({
                "name": "Awake",
                "version": "1.0",
                "properties": {
                    "keepDisplayOn": true,
                    "allowDisplayOffWhileLocked": false,
                    "mode": 2,
                    "intervalHours": -5,
                    "intervalMinutes": 4294967296,
                    "expirationDateTime": "invalid-date",
                    "customTrayTimes": {
                        "15 min": 900,
                        "zero": 0,
                        "negative": -10,
                        "fraction": 12.5,
                        "overflow": 5000000000,
                        "": 300,
                        "badType": "60",
                        "1 hour": 3600
                    }
                }
            })";

            const AwakeSettings s = ParseAwakeSettingsJson(json);
            Assert::IsTrue(s.keepDisplayOn);
            Assert::IsFalse(s.allowDisplayOffWhileLocked);
            Assert::AreEqual(static_cast<int>(AwakeMode::TIMED), static_cast<int>(s.mode));
            Assert::AreEqual(0U, s.intervalHours);
            Assert::AreEqual(1U, s.intervalMinutes);
            Assert::IsTrue(ParseIso8601ToUnixSeconds(s.expirationDateTime).has_value());

            Assert::AreEqual<size_t>(3, s.customTrayTimes.size());
            Assert::AreEqual(std::wstring(L"15 min"), s.customTrayTimes[0].first);
            Assert::AreEqual(900U, s.customTrayTimes[0].second);
            Assert::AreEqual(std::wstring(L"zero"), s.customTrayTimes[1].first);
            Assert::AreEqual(0U, s.customTrayTimes[1].second);
            Assert::AreEqual(std::wstring(L"1 hour"), s.customTrayTimes[2].first);
            Assert::AreEqual(3600U, s.customTrayTimes[2].second);
        }

        TEST_METHOD(DeeplyNestedJsonReturnsDefaultsSafely)
        {
            std::wstring nested(100, L'[');
            nested.append(100, L']');
            const AwakeSettings s = ParseAwakeSettingsJson(nested);
            Assert::AreEqual(static_cast<int>(AwakeMode::PASSIVE), static_cast<int>(s.mode));
        }

        TEST_METHOD(SerializesCanonicalSchemaAndRoundTrips)
        {
            AwakeSettings original;
            original.keepDisplayOn = true;
            original.allowDisplayOffWhileLocked = false;
            original.mode = AwakeMode::EXPIRABLE;
            original.intervalHours = 3;
            original.intervalMinutes = 45;
            original.expirationDateTime = L"2026-12-31T23:59:59Z";
            original.customTrayTimes = {
                { L"Quick \"10m\"", 600U },
                { L"Line\\Break\n2h", 7200U }
            };

            const std::wstring json = SerializeAwakeSettingsJson(original);
            Assert::IsTrue(json.find(L"\"name\": \"Awake\"") != std::wstring::npos);
            Assert::IsTrue(json.find(L"\"version\": \"1.0\"") != std::wstring::npos);
            Assert::IsTrue(json.find(L"\"mode\": 3") != std::wstring::npos);
            Assert::IsTrue(json.find(L"\"keepDisplayOn\": true") != std::wstring::npos);
            Assert::IsTrue(json.find(L"\"allowDisplayOffWhileLocked\": false") != std::wstring::npos);
            Assert::IsTrue(json.find(L"\"intervalHours\": 3") != std::wstring::npos);
            Assert::IsTrue(json.find(L"\"intervalMinutes\": 45") != std::wstring::npos);
            Assert::IsTrue(json.find(L"\"expirationDateTime\": \"2026-12-31T23:59:59Z\"") != std::wstring::npos);
            Assert::IsTrue(json.find(L"\"customTrayTimes\": {") != std::wstring::npos);

            const AwakeSettings roundTripped = ParseAwakeSettingsJson(json);
            Assert::AreEqual(original.keepDisplayOn, roundTripped.keepDisplayOn);
            Assert::AreEqual(original.allowDisplayOffWhileLocked, roundTripped.allowDisplayOffWhileLocked);
            Assert::AreEqual(static_cast<int>(original.mode), static_cast<int>(roundTripped.mode));
            Assert::AreEqual(original.intervalHours, roundTripped.intervalHours);
            Assert::AreEqual(original.intervalMinutes, roundTripped.intervalMinutes);
            Assert::AreEqual(original.expirationDateTime, roundTripped.expirationDateTime);
            Assert::AreEqual(original.customTrayTimes.size(), roundTripped.customTrayTimes.size());
            for (size_t i = 0; i < original.customTrayTimes.size(); ++i)
            {
                Assert::AreEqual(original.customTrayTimes[i].first, roundTripped.customTrayTimes[i].first);
                Assert::AreEqual(original.customTrayTimes[i].second, roundTripped.customTrayTimes[i].second);
            }
        }
    };

    TEST_CLASS(Iso8601AndDurationTests)
    {
    public:
        TEST_METHOD(ParsesUtcAndOffsetsEquivalently)
        {
            const auto epoch = ParseIso8601ToUnixSeconds(L"1970-01-01T00:00:00Z");
            Assert::IsTrue(epoch.has_value());
            Assert::AreEqual<int64_t>(0, *epoch);

            const auto utc = ParseIso8601ToUnixSeconds(L"2026-06-15T12:30:45Z");
            const auto utcFrac = ParseIso8601ToUnixSeconds(L"2026-06-15T12:30:45.1234567z");
            const auto plusOffset = ParseIso8601ToUnixSeconds(L"2026-06-15T14:30:45+02:00");
            const auto minusOffset = ParseIso8601ToUnixSeconds(L"2026-06-15T07:00:45-05:30");
            const auto compactOffset = ParseIso8601ToUnixSeconds(L"2026-06-15T15:30:45+0300");

            Assert::IsTrue(utc.has_value());
            Assert::IsTrue(utcFrac.has_value());
            Assert::IsTrue(plusOffset.has_value());
            Assert::IsTrue(minusOffset.has_value());
            Assert::IsTrue(compactOffset.has_value());

            Assert::AreEqual(*utc, *utcFrac);
            Assert::AreEqual(*utc, *plusOffset);
            Assert::AreEqual(*utc, *minusOffset);
            Assert::AreEqual(*utc, *compactOffset);
            Assert::AreEqual(std::wstring(L"2026-06-15T12:30:45Z"), FormatUnixSecondsToIso8601Utc(*utc));
        }

        TEST_METHOD(ParsesNaiveLocalTimestampConsistently)
        {
            const auto naive = ParseIso8601ToUnixSeconds(L"2026-01-15T08:00:00");
            Assert::IsTrue(naive.has_value());

            SYSTEMTIME localSt = {};
            localSt.wYear = 2026;
            localSt.wMonth = 1;
            localSt.wDay = 15;
            localSt.wHour = 8;
            SYSTEMTIME utcSt = {};
            Assert::IsTrue(TzSpecificLocalTimeToSystemTime(nullptr, &localSt, &utcSt) != FALSE);
            FILETIME utcFt = {};
            Assert::IsTrue(SystemTimeToFileTime(&utcSt, &utcFt) != FALSE);
            ULARGE_INTEGER uli = {};
            uli.LowPart = utcFt.dwLowDateTime;
            uli.HighPart = utcFt.dwHighDateTime;
            const int64_t expectedUnix = static_cast<int64_t>(uli.QuadPart / 10000000ULL) - 11644473600LL;
            Assert::AreEqual(expectedUnix, *naive);
        }

        TEST_METHOD(ValidatesLeapYearsAndRejectsInvalidTimestamps)
        {
            Assert::IsTrue(ParseIso8601ToUnixSeconds(L"2024-02-29T00:00:00Z").has_value());
            Assert::IsTrue(ParseIso8601ToUnixSeconds(L"2000-02-29T00:00:00Z").has_value());
            Assert::IsFalse(ParseIso8601ToUnixSeconds(L"2026-02-29T00:00:00Z").has_value());
            Assert::IsFalse(ParseIso8601ToUnixSeconds(L"1900-02-29T00:00:00Z").has_value());
            Assert::IsFalse(ParseIso8601ToUnixSeconds(L"2026-13-01T00:00:00Z").has_value());
            Assert::IsFalse(ParseIso8601ToUnixSeconds(L"2026-01-32T00:00:00Z").has_value());
            Assert::IsFalse(ParseIso8601ToUnixSeconds(L"2026-01-01T24:00:00Z").has_value());
            Assert::IsFalse(ParseIso8601ToUnixSeconds(L"2026-01-01T00:60:00Z").has_value());
            Assert::IsFalse(ParseIso8601ToUnixSeconds(L"2026-01-01T00:00:00+25:00").has_value());
            Assert::IsFalse(ParseIso8601ToUnixSeconds(L"2026-01-01T00:00:00Zextra").has_value());
            Assert::IsFalse(ParseIso8601ToUnixSeconds(L"2026-01-01T00:00:00.").has_value());
        }

        TEST_METHOD(ComputesRemainingAndTimedSeconds)
        {
            Assert::AreEqual<int64_t>(120, ComputeRemainingSeconds(1000, 880));
            Assert::AreEqual<int64_t>(0, ComputeRemainingSeconds(1000, 1000));
            Assert::AreEqual<int64_t>(0, ComputeRemainingSeconds(500, 1000));

            Assert::AreEqual(5400U, ComputeTimedSeconds(1U, 30U));
            Assert::AreEqual(0U, ComputeTimedSeconds(0U, 0U));
            Assert::AreEqual(std::numeric_limits<uint32_t>::max(), ComputeTimedSeconds(std::numeric_limits<uint32_t>::max(), 10U));

            Assert::AreEqual(std::wstring(L"00:00:00"), FormatRemainingDuration(-5));
            Assert::AreEqual(std::wstring(L"01:02:03"), FormatRemainingDuration(3723));
            Assert::AreEqual(std::wstring(L"2d 03:04:05"), FormatRemainingDuration(2 * 86400 + 3 * 3600 + 4 * 60 + 5));
        }
    };

    TEST_CLASS(TrayTimesTests)
    {
    public:
        TEST_METHOD(ReturnsDefaultsWhenEmptyOrAllZero)
        {
            AwakeSettings empty;
            const auto defaults = GetEffectiveTrayTimes(empty);
            Assert::AreEqual<size_t>(3, defaults.size());
            Assert::AreEqual(std::wstring(L"30 minutes"), defaults[0].first);
            Assert::AreEqual(1800U, defaults[0].second);
            Assert::AreEqual(std::wstring(L"1 hour"), defaults[1].first);
            Assert::AreEqual(3600U, defaults[1].second);
            Assert::AreEqual(std::wstring(L"2 hours"), defaults[2].first);
            Assert::AreEqual(7200U, defaults[2].second);

            AwakeSettings allZero;
            allZero.customTrayTimes = { { L"a", 0U }, { L"b", 0U } };
            Assert::AreEqual<size_t>(3, GetEffectiveTrayTimes(allZero).size());
        }

        TEST_METHOD(FiltersZeroEntriesAndPreservesOrder)
        {
            AwakeSettings s;
            s.customTrayTimes = {
                { L"zero", 0U },
                { L"45 min", 2700U },
                { L"", 600U },
                { L"10 min", 600U }
            };
            const auto effective = GetEffectiveTrayTimes(s);
            Assert::AreEqual<size_t>(2, effective.size());
            Assert::AreEqual(std::wstring(L"45 min"), effective[0].first);
            Assert::AreEqual(2700U, effective[0].second);
            Assert::AreEqual(std::wstring(L"10 min"), effective[1].first);
            Assert::AreEqual(600U, effective[1].second);
        }
    };

    TEST_CLASS(CliParsingTests)
    {
    public:
        TEST_METHOD(ParsesAllSupportedFlagsAndShortAliases)
        {
            const wchar_t* args1[] = {
                L"PowerToys.Awake.exe",
                L"--use-pt-config",
                L"--pid", L"4242",
                L"--display-on",
                L"--time-limit", L"300",
                L"--expire-at", L"2026-12-31T12:00:00Z"
            };
            const AwakeCliOptions o1 = ParseCommandLine(static_cast<int>(std::size(args1)), args1);
            Assert::IsFalse(o1.parseError);
            Assert::IsTrue(o1.usePtConfig);
            Assert::AreEqual<DWORD>(4242, o1.pid);
            Assert::IsTrue(o1.displayOn);
            Assert::AreEqual(300U, o1.timeLimitSeconds);
            Assert::AreEqual(std::wstring(L"2026-12-31T12:00:00Z"), o1.expireAt);

            const wchar_t* args2[] = {
                L"PowerToys.Awake.exe",
                L"-p", L"1234",
                L"-d",
                L"-t", L"0",
                L"-e", L"2026-12-31T12:00:00+02:00"
            };
            const AwakeCliOptions o2 = ParseCommandLine(static_cast<int>(std::size(args2)), args2);
            Assert::IsFalse(o2.parseError);
            Assert::IsFalse(o2.usePtConfig);
            Assert::AreEqual<DWORD>(1234, o2.pid);
            Assert::IsTrue(o2.displayOn);
            Assert::AreEqual(0U, o2.timeLimitSeconds);
            Assert::AreEqual(std::wstring(L"2026-12-31T12:00:00+02:00"), o2.expireAt);

            const wchar_t* args3[] = {
                L"PowerToys.Awake.exe",
                L"--pid=777",
                L"--time-limit=90",
                L"--display-on=false"
            };
            const AwakeCliOptions o3 = ParseCommandLine(static_cast<int>(std::size(args3)), args3);
            Assert::IsFalse(o3.parseError);
            Assert::AreEqual<DWORD>(777, o3.pid);
            Assert::AreEqual(90U, o3.timeLimitSeconds);
            Assert::IsFalse(o3.displayOn);
        }

        TEST_METHOD(RejectsInvalidAndMissingArguments)
        {
            const wchar_t* missingPid[] = { L"exe", L"--pid" };
            Assert::IsTrue(ParseCommandLine(2, missingPid).parseError);

            const wchar_t* zeroPid[] = { L"exe", L"--pid", L"0" };
            Assert::IsTrue(ParseCommandLine(3, zeroPid).parseError);

            const wchar_t* negPid[] = { L"exe", L"--pid", L"-1" };
            Assert::IsTrue(ParseCommandLine(3, negPid).parseError);

            const wchar_t* alphaTime[] = { L"exe", L"--time-limit", L"abc" };
            Assert::IsTrue(ParseCommandLine(3, alphaTime).parseError);

            const wchar_t* overflowTime[] = { L"exe", L"-t", L"99999999999" };
            Assert::IsTrue(ParseCommandLine(3, overflowTime).parseError);

            const wchar_t* badExpire[] = { L"exe", L"--expire-at", L"not-a-timestamp" };
            Assert::IsTrue(ParseCommandLine(3, badExpire).parseError);

            const wchar_t* missingExpire[] = { L"exe", L"-e" };
            Assert::IsTrue(ParseCommandLine(2, missingExpire).parseError);

            const wchar_t* unknownFlag[] = { L"exe", L"--does-not-exist" };
            Assert::IsTrue(ParseCommandLine(2, unknownFlag).parseError);
        }
    };
}
