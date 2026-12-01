// That the console fuzz target's console is wired: a line typed at it reaches flexPTP's command,
// whatever the receive interrupt's chunk size, and the line editor's history and escape handling
// are in the path. Without this, a fuzzer whose input never reached a handler would run clean.
#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "console_uut.h"

extern "C" {
#include <flexptp/settings_interface.h>
}

namespace {

void type(std::uint8_t chunk, const std::string &keys) {
    std::vector<std::uint8_t> in{static_cast<std::uint8_t>(chunk - 1U)};
    in.insert(in.end(), keys.begin(), keys.end());
    console_uut_run(in.data(), in.size());
}

TEST(Console, ATypedCommandReachesFlexptp) {
    for (const std::uint8_t chunk : {1, 3, 16}) {
        type(chunk, "ptp domain 7\r");
        EXPECT_EQ(ptp_get_domain(), 7) << "chunk " << int{chunk};
    }
}

TEST(Console, BackspaceAndHistoryAreInThePath) {
    type(1, "ptp domain 4\x08" "5\r");  // the 4 deleted
    EXPECT_EQ(ptp_get_domain(), 5);
    type(2, "ptp domain 6\rptp domain 2\r\x1b[A\x1b[A\r");  // up twice: the first line again
    EXPECT_EQ(ptp_get_domain(), 6);
}

TEST(Console, EachSessionStartsFromTheSameEngine) {
    type(4, "ptp domain 9\r");
    type(4, "");
    EXPECT_EQ(ptp_get_domain(), 0) << "a session inherited the last one's settings";
}

TEST(Console, StoppingLeavesNoCommand) {
    type(4, "ptp info\rptp reset\r?\r");
    EXPECT_EQ(console_uut_commands(), 0);
}

}  // namespace
