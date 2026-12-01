// The engine fuzz target's seeds, replayed: what makes a seed worth having, and a crash file
// worth keeping, is that the input alone repeats the session.
//
// Each seed was recorded against a simulated master (ptp_engine_seeds.cpp), so replaying it must
// reach the state the master took the engine to -- slaved and completing Sync cycles, or master
// -- and every seed must come out the same whatever ran before it in the process. The second is
// the one libFuzzer depends on: it runs millions of inputs in one process, and an input whose
// effect depends on the one before cannot be reproduced from its crash file. flexPTP keeps state
// across unregistering and registering again (its settings, which the firmware relies on), so
// this replays every seed in two orders and compares digests of everything the engine sent.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "ptp_engine_driver.h"

extern "C" {
#include <flexptp/ptp_types.h>
}

namespace {

namespace fs = std::filesystem;

using Corpus = std::map<std::string, std::vector<std::uint8_t>>;

Corpus load() {
    Corpus corpus;
    const fs::path dir = "patches/flexptp/test/fuzz/ptp_engine_fuzz/seeds";
    for (const auto &entry : fs::directory_iterator(dir)) {
        std::ifstream in(entry.path(), std::ios::binary);
        corpus[entry.path().filename().string()] = {std::istreambuf_iterator<char>(in),
                                                    std::istreambuf_iterator<char>()};
    }
    return corpus;
}

ptpfuzz::Outcome replay(const std::vector<std::uint8_t> &input) {
    return ptpfuzz::run(input.data(), input.size());
}

class Replay : public ::testing::Test {
  protected:
    const Corpus corpus_ = load();
    ptpfuzz::Outcome seed(const std::string &name) {
        const auto it = corpus_.find(name);
        EXPECT_NE(it, corpus_.end()) << name;
        return (it == corpus_.end()) ? ptpfuzz::Outcome{} : replay(it->second);
    }
};

TEST_F(Replay, EverySeedComesOutTheSameWhateverRanBeforeIt) {
    ASSERT_GE(corpus_.size(), 7U);
    std::map<std::string, std::uint64_t> forward;
    for (const auto &[name, input] : corpus_) {
        forward[name] = replay(input).digest;
    }
    // Backwards, and each seed straight after one that changes settings the others do not.
    std::vector<std::string> names;
    for (const auto &[name, input] : corpus_) {
        names.push_back(name);
    }
    std::reverse(names.begin(), names.end());
    for (const std::string &name : names) {
        (void)seed("gptp_p2p_slave");
        (void)seed("e2e_8023_slave");
        EXPECT_EQ(replay(corpus_.at(name)).digest, forward[name]) << name << " depends on what ran before it";
    }
}

TEST_F(Replay, TheSlaveSessionsSlaveAndCompleteTheirCycles) {
    for (const char *name : {"e2e_ipv4_slave", "e2e_8023_slave", "one_step_slave", "gptp_p2p_slave",
                             "malformed_and_foreign", "better_master_appears"}) {
        const ptpfuzz::Outcome o = seed(name);
        EXPECT_EQ(o.bmca_state, PTP_BMCA_SLAVE) << name;
        EXPECT_GE(o.syncs, 3U) << name;
    }
    // Two-step: each accepted Sync completed by its Follow_Up.
    EXPECT_GE(seed("e2e_ipv4_slave").cycles, 5U);
    EXPECT_GE(seed("gptp_p2p_slave").cycles, 3U);
}

TEST_F(Replay, TheMasterSessionMastersAndAnswers) {
    const ptpfuzz::Outcome o = seed("master_answers_delay_req");
    EXPECT_EQ(o.bmca_state, PTP_BMCA_MASTER);
    EXPECT_GT(o.transmitted, 0U);
}

TEST_F(Replay, AnEmptyInputAndAnyPrefixOfASeedRun) {
    (void)replay({});
    const std::vector<std::uint8_t> &s = corpus_.at("malformed_and_foreign");
    for (std::size_t n = 0; n < s.size(); n += 97U) {
        (void)replay(std::vector<std::uint8_t>(s.begin(), s.begin() + static_cast<std::ptrdiff_t>(n)));
    }
}

}  // namespace
