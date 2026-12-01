// flexPTP's time arithmetic: finding U20.
//
// Time is int64_t nanoseconds, about 292 years either way; a received timestamp carries 48-bit
// seconds, nearly nine million years. A far-future timestamp overflowed nsI()'s product, and the
// sums addTime() and subTime() make of such values -- signed overflow, undefined behaviour. U20
// does the arithmetic in uint64_t and converts back, which is what the hardware's instructions do
// anyway.
//
// So, as for U15, these pass without U20 in a plain build: GCC wraps. Under --config=asan, which
// carries UBSan and stops at its first report, the out-of-range cases fail without it. The
// in-range ones pin that nothing a real timestamp produces has changed.
#include <gtest/gtest.h>

#include <cstdint>

extern "C" {
#include <flexptp/timeutils.h>
}

// The application's console. Nothing here logs, but the engine links against it.
extern "C" void MSG(const char *format, ...) { (void)format; }

namespace {

constexpr int64_t kNs = 1000000000LL;

// What two's-complement hardware gives: the product and sum modulo 2^64.
int64_t wrapped_ns(uint64_t sec, uint32_t nanosec) {
    return static_cast<int64_t>(sec * static_cast<uint64_t>(kNs) + nanosec);
}

TEST(TimeArithmetic, InRangeTimestampsAreExact) {
    const TimestampI a{1764547200, 123456789};   // 2025-12-01, as a master sends it today
    const TimestampI b{1764547199, 999999999};
    EXPECT_EQ(nsI(&a), 1764547200LL * kNs + 123456789);
    TimestampI d;
    subTime(&d, &a, &b);
    EXPECT_EQ(d.sec, 0);
    EXPECT_EQ(d.nanosec, 123456790);
    addTime(&d, &a, &b);
    EXPECT_EQ(nsI(&d), nsI(&a) + nsI(&b));
    divTime(&d, &a, 2);
    EXPECT_EQ(nsI(&d), nsI(&a) / 2);
    // tsToTick() is for an offset -- the slave's error, after a coarse step -- not a time of day.
    const TimestampI offset{0, 123456789};
    EXPECT_EQ(tsToTick(&offset, 250000000), 30864197LL);
    const TimestampI behind{-1, -500000000};
    EXPECT_EQ(tsToTick(&behind, 250000000), -375000000LL);
}

TEST(TimeArithmetic, U20_AFarFutureTimestampWrapsRatherThanOverflowing) {
    // 2^40 - 1 seconds, the fuzzer's: about 35 000 years past the epoch.
    const TimestampI far{1099511627775LL, 0};
    EXPECT_EQ(nsI(&far), wrapped_ns((uint64_t{1} << 40) - 1, 0));
    // The largest 48-bit seconds a timestamp can carry.
    const TimestampI max48{281474976710655LL, 999999999};
    EXPECT_EQ(nsI(&max48), wrapped_ns((uint64_t{1} << 48) - 1, 999999999));
}

TEST(TimeArithmetic, U20_SumsOfLargeValuesWrap) {
    // Each just in range, their sum and difference not.
    const TimestampI big{9000000000LL, 0};       // 9e18 ns
    const TimestampI neg{-9000000000LL, 0};
    TimestampI r;
    addTime(&r, &big, &big);
    EXPECT_EQ(nsI(&r), static_cast<int64_t>(uint64_t{9000000000000000000ULL} * 2U));
    subTime(&r, &neg, &big);
    EXPECT_EQ(nsI(&r), static_cast<int64_t>(uint64_t{0} - uint64_t{18000000000000000000ULL}));
}

}  // namespace
