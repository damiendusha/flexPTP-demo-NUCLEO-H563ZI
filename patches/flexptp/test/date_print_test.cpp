// flexPTP's tsPrint(), behind the `time` command, at the year boundaries: finding U17.
//
// tsPrint() splits the seconds since 1970 into four-year blocks (common, common, leap, common)
// and then into years, moving to the next year when `rem > T_SEC_PER_YEAR`. It should be `>=`:
// at the first second of a year rem is exactly one year's worth, so it stays in the year before,
// as day 366 -- or 367 after a leap year. No month holds that day, so the loop that finds the
// month never assigns it, and the uninitialised `month` is printed. Three years in every four,
// the first second of the year printed the wrong year, an impossible day and a month off the
// stack: 2025-01-01 00:00:00 came out as "367-01-2024 00:00:0", the three-digit day pushing the
// last digit out of the 20-byte buffer.
//
// The expected strings are `date -u -d @<seconds> '+%d-%m-%Y %H:%M:%S'`.

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <string>

extern "C" {
#include <flexptp/timeutils.h>
}

// The application's console. Nothing here logs, but the engine links against it.
extern "C" void MSG(const char *format, ...) { (void)format; }

namespace {

// tsPrint() is told it has 20 bytes ("DD-MM-YYYY HH:MM:SS" and its terminator). The ones after
// are a canary: it must not write past what it was given.
std::string print(std::int64_t sec) {
    char buf[32];
    std::memset(buf, '#', sizeof buf);
    TimestampI ts{};
    ts.sec = sec;
    ts.nanosec = 0;
    tsPrint(buf, &ts);
    for (std::size_t i = 20; i < sizeof buf; i++) {
        EXPECT_EQ(buf[i], '#') << "tsPrint() wrote byte " << i;
    }
    return std::string(buf, strnlen(buf, 20));
}

TEST(DatePrint, TheFirstSecondOfEveryYearInAFourYearBlock) {
    EXPECT_EQ(print(0), "01-01-1970 00:00:00");
    EXPECT_EQ(print(31536000), "01-01-1971 00:00:00");
    EXPECT_EQ(print(63072000), "01-01-1972 00:00:00");
    EXPECT_EQ(print(94694400), "01-01-1973 00:00:00");
    EXPECT_EQ(print(126230400), "01-01-1974 00:00:00");
}

TEST(DatePrint, TheFirstSecondOfThisDecadesYears) {
    EXPECT_EQ(print(1735689600), "01-01-2025 00:00:00");
    EXPECT_EQ(print(1767225600), "01-01-2026 00:00:00");
    EXPECT_EQ(print(1798761600), "01-01-2027 00:00:00");
    EXPECT_EQ(print(1830297600), "01-01-2028 00:00:00");
}

TEST(DatePrint, TheLastSecondOfAYear) {
    EXPECT_EQ(print(63071999), "31-12-1971 23:59:59");
    EXPECT_EQ(print(94694399), "31-12-1972 23:59:59"); // a leap year's day 366
    EXPECT_EQ(print(126230399), "31-12-1973 23:59:59");
    EXPECT_EQ(print(1735689599), "31-12-2024 23:59:59");
}

TEST(DatePrint, AroundTheLeapDay) {
    EXPECT_EQ(print(1709210096), "29-02-2024 12:34:56");
    EXPECT_EQ(print(1709251200), "01-03-2024 00:00:00");
}

TEST(DatePrint, AnOrdinaryDayAndTime) {
    EXPECT_EQ(print(1751328000), "01-07-2025 00:00:00");
    EXPECT_EQ(print(1795940142), "29-11-2026 08:15:42");
}

} // namespace
