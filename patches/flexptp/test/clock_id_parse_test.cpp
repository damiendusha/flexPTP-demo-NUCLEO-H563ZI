// hextoclkid(), behind `ptp master prefer <clockid>`: finding U21.
//
// It places hex digit i at bit 4 * i, and nothing stopped it at the sixteen digits a clock
// identity has, so a seventeenth shifted a uint64_t by 64 -- undefined behaviour, from the
// console. The console fuzz target found it (tools/fuzz). U21 reads at most sixteen.
//
// As for U15 and U20, the long case passes without the fix in a plain build; under --config=asan,
// which carries UBSan and stops at its first report, it fails. The others pin the parse itself.
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>

extern "C" {
#include <flexptp/clock_utils.h>
}

// The application's console. Nothing here logs, but the engine links against it.
extern "C" void MSG(const char *format, ...) { (void)format; }

namespace {

// A clock identity as flexPTP holds it: its eight bytes in the order the string names them.
std::uint64_t identity(const std::array<std::uint8_t, 8> &bytes) {
    std::uint64_t id = 0;
    std::memcpy(&id, bytes.data(), sizeof(id));
    return id;
}

const std::uint64_t kMaster = identity({0x00, 0xa0, 0xc9, 0xff, 0xfe, 0x26, 0x21, 0xe4});

TEST(ClockIdParse, SixteenDigitsInOrder) {
    EXPECT_EQ(hextoclkid("00a0c9fffe2621e4"), kMaster);
    EXPECT_EQ(hextoclkid("00A0C9FFFE2621E4"), kMaster);
}

TEST(ClockIdParse, StopsAtTheFirstCharacterThatIsNotHex) {
    EXPECT_EQ(hextoclkid("00a0c9fffe2621e4:1"), kMaster);
    EXPECT_EQ(hextoclkid("12"), identity({0x12, 0, 0, 0, 0, 0, 0, 0}));
    EXPECT_EQ(hextoclkid(""), 0U);
}

TEST(ClockIdParse, U21_DigitsPastTheSixteenthAreIgnored) {
    EXPECT_EQ(hextoclkid("00a0c9fffe2621e4ff"), kMaster);
    EXPECT_EQ(hextoclkid("00a0c9fffe2621e4ffffffffffffffffffffffffffffffffffffffffffffffff"), kMaster);
}

}  // namespace
