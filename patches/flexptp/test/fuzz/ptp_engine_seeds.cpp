// Seeds for ptp_engine_fuzz: sessions with a simulated master, recorded.
//
// Each seed is a Recorder's output: the steps a master took against the real engine, answering
// its Delay_Req and Pdelay_Req as they came -- which needs the engine's own sequence numbers and
// clock identity, so it can only be done by running it. Replayed, a seed takes the fuzzer straight
// to the engine slaved and syncing (or mastering), where a malformed message has state to
// corrupt, rather than leaving it to find a valid Announce, wait out the BMCA and then find a
// Sync and Follow_Up whose sequence numbers match.
//
// The master is rx_validation_test's: 500 ns away, Announce once a second, two-step Sync once a
// second, a Delay_Resp to every Delay_Req.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "ptp_engine_driver.h"
#include "ptp_wire.h"
#include "seeds.h"

extern "C" {
#include "fake_port.h"
#include <flexptp/ptp_core.h>
#include <flexptp/ptp_profile_presets.h>
}

namespace {

using ptpfuzz::Recorder;
using wire::Bytes;
using wire::Port;

constexpr std::int64_t kTickNs = static_cast<std::int64_t>(PTP_HEARTBEAT_TICKRATE_MS) * 1000000LL;
constexpr std::int64_t kSecondNs = 1000000000LL;
constexpr std::int64_t kPathNs = 500;
const Port kMaster{{0x00, 0xa0, 0xc9, 0xff, 0xfe, 0x26, 0x21, 0xe4}, 1};
const Port kForeign{{0x02, 0x00, 0x00, 0xff, 0xfe, 0x00, 0x00, 0x01}, 1};
const Port kBetter{{0x00, 0x11, 0x22, 0xff, 0xfe, 0x33, 0x44, 0x55}, 1};
const Port kSlave{{0x02, 0x00, 0x00, 0xff, 0xfe, 0x00, 0x00, 0x77}, 1};

std::uint8_t preset(const char *name) {
    for (std::size_t i = 0; i < ptp_profile_preset_cnt(); i++) {
        if (std::strcmp(ptp_profile_preset_get_name(i), name) == 0) {
            return static_cast<std::uint8_t>(i);
        }
    }
    std::abort();
}

Port own_port() {
    Port p;
    std::memcpy(p.id.data(), &gPtpCoreState.hwoptions.clockIdentity, 8);
    p.number = 1;
    return p;
}

// A simulated master (and, in P2P, link peer) on one transport.
class Master {
  public:
    Master(Recorder &r, int tp, std::uint8_t tspec = 0) : r_(r), tp_(tp), tspec_(tspec) {}

    Port port = kMaster;
    std::uint8_t priority1 = 100;
    bool announcing = true;

    void rx(Bytes b) {
        b[0] = static_cast<std::uint8_t>((b[0] & 0x0FU) | (static_cast<unsigned>(tspec_) << 4U));
        r_.frame(tp_, b);
    }

    // One heartbeat: Announce on the second, and an answer to whatever the engine asked.
    void tick() {
        r_.ticks(1);
        if (announcing && ((announce_clock_ += kTickNs) >= kSecondNs)) {
            announce_clock_ = 0;
            rx(wire::announce(port, ann_seq_++, priority1, port.id));
        }
        answer();
    }

    void answer() {
        if (g_fake.tx_by_type[wire::kDelayReq] != delreqs_seen_) {
            delreqs_seen_ = g_fake.tx_by_type[wire::kDelayReq];
            rx(wire::delay_resp(port, g_fake.last_tx_seq[wire::kDelayReq], fake_now_ns() + kPathNs, own_port()));
        }
        if (g_fake.tx_by_type[wire::kPDelayReq] != pdelreqs_seen_) {
            pdelreqs_seen_ = g_fake.tx_by_type[wire::kPDelayReq];
            const std::uint16_t seq = g_fake.last_tx_seq[wire::kPDelayReq];
            const std::int64_t t2 = fake_now_ns() + kPathNs;
            rx(wire::pdelay_resp(port, seq, t2, own_port(), tspec_));
            rx(wire::pdelay_resp_follow_up(port, seq, t2 + 1000, own_port(), tspec_));
        }
    }

    void run(std::int64_t ns) {
        for (std::int64_t t = 0; t < ns; t += kTickNs) {
            tick();
        }
    }

    bool slave_within(int max_ticks) {
        for (int i = 0; (i < max_ticks) && (gPtpCoreState.bmca.state != PTP_BMCA_SLAVE); i++) {
            tick();
        }
        return gPtpCoreState.bmca.state == PTP_BMCA_SLAVE;
    }

    // One Sync cycle, two-step unless told otherwise; `between` runs after the Sync.
    template <typename F>
    void cycle(bool two_step, F between) {
        const std::uint16_t seq = sync_seq_++;
        const std::int64_t t2 = fake_now_ns();
        rx(wire::sync(port, seq, two_step, two_step ? 0 : t2 - kPathNs));
        between(seq);
        if (two_step) {
            rx(wire::follow_up(port, seq, t2 - kPathNs));
        }
        run(kSecondNs);
    }
    void cycle(bool two_step = true) {
        cycle(two_step, [](std::uint16_t) {});
    }

    Recorder &rec() { return r_; }
    int tp() const { return tp_; }

  private:
    Recorder &r_;
    int tp_;
    std::uint8_t tspec_;
    std::int64_t announce_clock_ = 0;
    std::uint16_t ann_seq_ = 0;
    std::uint16_t sync_seq_ = 100;
    std::uint32_t delreqs_seen_ = 0;
    std::uint32_t pdelreqs_seen_ = 0;
};

void must(bool ok, const char *what) {
    if (!ok) {
        std::cerr << "seed scenario did not reach its state: " << what << " (BMCA state "
                  << static_cast<int>(gPtpCoreState.bmca.state) << ", " << g_fake.tx_by_type[wire::kAnnounce]
                  << " Announces sent, " << g_fake.clock_steps << " clock steps)\n";
        std::abort();
    }
}

std::vector<std::uint8_t> slave_session(int tp, int cycles, bool two_step = true) {
    Recorder r;
    if (tp == PTP_TP_802_3) {
        r.setting(ptpfuzz::kTransport, 1);
    }
    Master m(r, tp);
    must(m.slave_within(400), "slave");
    for (int i = 0; i < cycles; i++) {
        m.cycle(two_step);
    }
    return r.finish();
}

std::vector<std::uint8_t> gptp_session() {
    Recorder r;
    r.setting(ptpfuzz::kProfile, preset("gPTP"));
    Master m(r, PTP_TP_802_3, 1);
    must(m.slave_within(400), "gPTP slave");
    for (int i = 0; i < 3; i++) {
        // The link peer asks for its own delay measurement too, mid-cycle, as a neighbour does.
        m.cycle(true, [&](std::uint16_t seq) { m.rx(wire::pdelay_req(kForeign, seq, 1)); });
    }
    return r.finish();
}

std::vector<std::uint8_t> master_session() {
    Recorder r;
    Master m(r, PTP_TP_IPv4);
    m.announcing = false;
    for (int i = 0; (i < 600) && (gPtpCoreState.bmca.state != PTP_BMCA_MASTER); i++) {
        m.tick();
    }
    must(gPtpCoreState.bmca.state == PTP_BMCA_MASTER, "master");
    for (std::uint16_t seq = 0; seq < 4; seq++) {
        m.rx(wire::delay_req(kSlave, seq));
        m.run(kSecondNs / 2);
    }
    return r.finish();
}

// U12 and U13's interference, each kind between a Sync and its Follow_Up.
std::vector<std::uint8_t> hostile_session() {
    Recorder r;
    Master m(r, PTP_TP_IPv4);
    must(m.slave_within(400), "slave");
    m.cycle();
    m.cycle(true, [&](std::uint16_t seq) {
        m.rx(Bytes{0x00});                                // one byte
        Bytes short_hdr = wire::sync(kMaster, seq);
        short_hdr.resize(33);
        m.rx(short_hdr);                                  // a header cut short
    });
    m.cycle(true, [&](std::uint16_t seq) {
        Bytes v1 = wire::sync(kMaster, seq);
        v1[1] = 0x01;
        m.rx(v1);                                         // PTPv1
        Bytes len = wire::follow_up(kMaster, seq, 0);
        len[2] = 0;
        len[3] = 34;
        m.rx(len);                                        // messageLength too short for its type
    });
    m.cycle(true, [&](std::uint16_t seq) {
        m.rx(wire::sync(kForeign, seq));                  // another clock's Sync
        m.rx(wire::follow_up(kForeign, seq, 0));
        Port other = kMaster;
        other.number = 2;
        m.rx(wire::sync(other, seq));                     // the master's other port
    });
    m.cycle(true, [&](std::uint16_t seq) {
        Bytes big = wire::follow_up(kMaster, seq, 0);
        big.resize(1500, 0xA5);                           // padded to a full frame
        m.rx(big);
        m.rx(wire::sync(kMaster, static_cast<std::uint16_t>(seq + 1)));  // a new Sync, restarting
    });
    return r.finish();
}

std::vector<std::uint8_t> better_master_session() {
    Recorder r;
    Master m(r, PTP_TP_IPv4);
    must(m.slave_within(400), "slave");
    m.cycle();
    m.port = kBetter;
    m.priority1 = 50;
    m.run(6 * kSecondNs);
    m.cycle();
    m.cycle();
    return r.finish();
}

}  // namespace

int main(int argc, char **argv) {
    std::vector<fuzz::Seed> seeds;
    seeds.push_back({"e2e_ipv4_slave", slave_session(PTP_TP_IPv4, 5)});
    seeds.push_back({"e2e_8023_slave", slave_session(PTP_TP_802_3, 3)});
    seeds.push_back({"one_step_slave", slave_session(PTP_TP_IPv4, 3, false)});
    seeds.push_back({"gptp_p2p_slave", gptp_session()});
    seeds.push_back({"master_answers_delay_req", master_session()});
    seeds.push_back({"malformed_and_foreign", hostile_session()});
    seeds.push_back({"better_master_appears", better_master_session()});
    return fuzz::seeds_main(argc, argv, seeds);
}
