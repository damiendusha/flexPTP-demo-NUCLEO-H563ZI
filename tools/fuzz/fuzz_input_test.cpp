// What a corpus file means, pinned: if the reader's byte order or its behaviour at the end of the
// input moved, every committed seed would silently mean something else.
#include "fuzz_input.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

namespace {

TEST(FuzzInput, ReadsBigEndianInOrder) {
    const std::array<std::uint8_t, 7> data{0x12, 0x34, 0xDE, 0xAD, 0xBE, 0xEF, 0x7F};
    fuzz::Input in(data.data(), data.size());
    EXPECT_EQ(in.u16(), 0x1234U);
    EXPECT_EQ(in.u32(), 0xDEADBEEFU);
    EXPECT_EQ(in.u8(), 0x7FU);
    EXPECT_TRUE(in.exhausted());
}

TEST(FuzzInput, ReadsZerosPastTheEndAndStaysExhausted) {
    const std::array<std::uint8_t, 1> data{0xAB};
    fuzz::Input in(data.data(), data.size());
    EXPECT_FALSE(in.exhausted());
    EXPECT_EQ(in.u16(), 0xAB00U) << "the missing low byte reads as zero";
    EXPECT_TRUE(in.exhausted());
    EXPECT_EQ(in.u32(), 0U);
    EXPECT_EQ(in.remaining(), 0U);
}

TEST(FuzzInput, AShortCopyCopiesWhatThereIsAndExhausts) {
    const std::array<std::uint8_t, 3> data{1, 2, 3};
    fuzz::Input in(data.data(), data.size());
    in.u8();
    std::array<std::uint8_t, 4> out{9, 9, 9, 9};
    EXPECT_EQ(in.bytes(out.data(), out.size()), 2U);
    EXPECT_EQ(out[0], 2U);
    EXPECT_EQ(out[1], 3U);
    EXPECT_EQ(out[2], 9U) << "nothing written past what was copied";
    EXPECT_TRUE(in.exhausted());
}

TEST(FuzzInput, AnExactCopyLeavesItExhaustedButNotOverrun) {
    const std::array<std::uint8_t, 2> data{1, 2};
    fuzz::Input in(data.data(), data.size());
    std::array<std::uint8_t, 2> out{};
    EXPECT_EQ(in.bytes(out.data(), out.size()), 2U);
    EXPECT_TRUE(in.exhausted());
    std::size_t n = 99;
    in.rest(&n);
    EXPECT_EQ(n, 0U);
}

TEST(FuzzInput, RestTakesEverythingLeft) {
    const std::array<std::uint8_t, 4> data{1, 2, 3, 4};
    fuzz::Input in(data.data(), data.size());
    in.u8();
    std::size_t n = 0;
    const std::uint8_t *p = in.rest(&n);
    ASSERT_EQ(n, 3U);
    EXPECT_EQ(p[0], 2U);
    EXPECT_TRUE(in.exhausted());
}

}  // namespace
