#include "ptp_engine_driver.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <memory>

#include "fuzz_input.h"

extern "C" {
#include "fake_port.h"
#include <flexptp/logging.h>
#include <flexptp/ptp_core.h>
#include <flexptp/ptp_profile_presets.h>
#include <flexptp/settings_interface.h>
#include <flexptp/task_ptp.h>
}

// flexPTP's log output, formatted and dropped. Formatted rather than ignored, as rx_validation_test
// ignores it: every log is switched on below, so the engine's print paths -- the timestamps, the
// BMCA states, its own formatting helpers -- run on whatever the input makes of its state.
extern "C" void MSG(const char *format, ...) {
    char line[512];
    va_list ap;
    va_start(ap, format);
    (void)std::vsnprintf(line, sizeof(line), format, ap);
    va_end(ap);
}

namespace ptpfuzz {

namespace {

constexpr std::int64_t kTickNs = static_cast<std::int64_t>(PTP_HEARTBEAT_TICKRATE_MS) * 1000000LL;

void require(bool ok) {
    if (!ok) {
        std::abort();
    }
}

// FNV-1a, over everything transmitted since begin().
constexpr std::uint64_t kFnvOffset = 0xcbf29ce484222325ULL;
constexpr std::uint64_t kFnvPrime = 0x100000001b3ULL;
std::uint64_t s_tx_digest = kFnvOffset;

std::uint64_t fnv(std::uint64_t h, const std::uint8_t *p, std::size_t n) {
    for (std::size_t i = 0; i < n; i++) {
        h = (h ^ p[i]) * kFnvPrime;
    }
    return h;
}

void digest_tx(const std::uint8_t *data, std::uint32_t size) {
    s_tx_digest = fnv(s_tx_digest, data, size);
}

unsigned transmitted() {
    unsigned n = 0;
    for (const std::uint32_t c : g_fake.tx_by_type) {
        n += c;
    }
    return n;
}

}  // namespace

void Engine::begin() {
    // The core state as the process started, which is what the firmware boots with. flexPTP keeps
    // its settings in it -- the profile, the priorities, a preferred master -- across unregistering
    // and registering again, which the firmware relies on for `ptp reset`; here, one input's
    // settings would become the next one's, and a crash need not reproduce from its own file.
    // The rest of its state, reg_task_ptp() rebuilds: the queues, the servo, the message
    // templates (tools/fuzz's determinism test checks that, by replaying the seeds in two orders).
    static const PtpCoreState pristine = gPtpCoreState;
    gPtpCoreState = pristine;

    fake_reset();
    s_tx_digest = kFnvOffset;
    g_fake_tx_hook = digest_tx;
    require(reg_task_ptp());
    for (int id = 0; id < PTP_LOG_N; id++) {
        ptp_log_enable(id, true);
    }
    task_ptp();  // the reset reg_task_ptp() queued
    ticks_ = 0;
}

void Engine::end() { unreg_task_ptp(); }

std::uint64_t Engine::digest() const {
    std::uint64_t h = s_tx_digest;
    h = fnv(h, reinterpret_cast<const std::uint8_t *>(&g_fake.clock_steps), sizeof(g_fake.clock_steps));
    h = fnv(h, reinterpret_cast<const std::uint8_t *>(g_fake.events), sizeof(g_fake.events));
    const auto state = static_cast<std::uint32_t>(gPtpCoreState.bmca.state);
    return fnv(h, reinterpret_cast<const std::uint8_t *>(&state), sizeof(state));
}

// The engine answers what it receives and keeps its own schedule; it must not be possible to make
// it transmit without bound. One received message is answered with at most two (a Pdelay_Resp
// and its Follow_Up); one heartbeat sends at most what its schedules fall due on (Sync, Follow_Up,
// Announce, a delay request), and a setting at most what a reset does.
void Engine::check_transmissions(unsigned before, unsigned allowed) const {
    require(transmitted() - before <= allowed);
}

void Engine::frame(int tp, const std::uint8_t *p, std::size_t n) {
    const std::int64_t t = fake_now_ns();
    frame_at(tp, static_cast<std::uint32_t>(t / 1000000000LL), static_cast<std::uint32_t>(t % 1000000000LL), p, n);
}

void Engine::frame_at(int tp, std::uint32_t s, std::uint32_t ns, const std::uint8_t *p, std::size_t n) {
    // Exactly n bytes on the heap, as the network stack hands them over: a read past the datagram
    // is ASan's, where in the firmware it would read the next packet's bytes.
    std::unique_ptr<std::uint8_t[]> msg(new std::uint8_t[n]);
    std::copy(p, p + n, msg.get());
    const unsigned before = transmitted();
    ptp_receive_enqueue(msg.get(), static_cast<std::uint32_t>(n), s, ns, tp);
    task_ptp();
    check_transmissions(before, 2U);
}

void Engine::ticks(unsigned n) {
    for (unsigned i = 0; (i < n) && (ticks_ < kMaxTicks); i++, ticks_++) {
        const unsigned before = transmitted();
        fake_advance_ns(kTickNs);
        ptp_heartbeat_tmr_cb();
        task_ptp();
        check_transmissions(before, 4U);
    }
}

void Engine::setting(unsigned which, std::uint8_t value) {
    const unsigned before = transmitted();
    switch (which % kSettingCount) {
    case kTransport:
        ptp_set_transport_type(((value & 1U) != 0U) ? PTP_TP_802_3 : PTP_TP_IPv4);
        break;
    case kDelayMechanism:
        ptp_set_delay_mechanism(((value & 1U) != 0U) ? PTP_DM_P2P : PTP_DM_E2E);
        break;
    case kTransportSpecific:
        ptp_set_transport_specific(((value & 1U) != 0U) ? PTP_TSPEC_GPTP_8021AS : PTP_TSPEC_UNKNOWN_DEF);
        break;
    case kDomain:
        ptp_set_domain(value);
        break;
    case kProfile: {
        const std::size_t count = ptp_profile_preset_cnt();
        if (count > 0U) {
            ptp_load_profile(ptp_profile_preset_get(ptp_profile_preset_get_name(value % count)));
        }
        break;
    }
    case kPriority1:
        ptp_set_priority1(value);
        break;
    case kPreferMaster:
    default:
        if (value == 0U) {
            ptp_unprefer_master_clock();
        } else {
            ptp_prefer_master_clock(0x0101010101010101ULL * value);
        }
        break;
    }
    task_ptp();
    check_transmissions(before, 4U);
}

Outcome run(const std::uint8_t *data, std::size_t size) {
    fuzz::Input in(data, size);
    Engine engine;
    engine.begin();
    std::uint8_t frame[kMaxFrame];
    while (!in.exhausted()) {
        const std::uint8_t op = in.u8();
        switch (op & 0xC0U) {
        case kFrame: {
            const std::size_t got = in.bytes(frame, in.u16() % (kMaxFrame + 1U));
            engine.frame(op & 1U, frame, got);
            break;
        }
        case kTicks:
            engine.ticks((op & 0x3FU) + 1U);
            break;
        case kFrameAt: {
            const std::uint32_t s = in.u32();
            const std::uint32_t ns = in.u32() % 1000000000U;
            const std::size_t got = in.bytes(frame, in.u16() % (kMaxFrame + 1U));
            engine.frame_at(op & 1U, s, ns, frame, got);
            break;
        }
        case kSetting:
        default:
            engine.setting(op & 0x3FU, in.u8());
            break;
        }
    }
    const Outcome outcome{engine.digest(), static_cast<int>(gPtpCoreState.bmca.state),
                          g_fake.events[PTP_UEV_SYNC_RECVED], g_fake.events[PTP_UEV_FOLLOW_UP_RECVED],
                          transmitted()};
    engine.end();
    return outcome;
}

void Recorder::put16(std::uint16_t v) {
    out_.push_back(static_cast<std::uint8_t>(v >> 8));
    out_.push_back(static_cast<std::uint8_t>(v & 0xFFU));
}

void Recorder::put32(std::uint32_t v) {
    put16(static_cast<std::uint16_t>(v >> 16));
    put16(static_cast<std::uint16_t>(v & 0xFFFFU));
}

void Recorder::frame(int tp, const std::vector<std::uint8_t> &b) {
    require(b.size() <= kMaxFrame);
    out_.push_back(static_cast<std::uint8_t>(kFrame | (static_cast<unsigned>(tp) & 1U)));
    put16(static_cast<std::uint16_t>(b.size()));
    out_.insert(out_.end(), b.begin(), b.end());
    engine_.frame(tp, b.data(), b.size());
}

void Recorder::frame_at(int tp, std::uint32_t s, std::uint32_t ns, const std::vector<std::uint8_t> &b) {
    require((b.size() <= kMaxFrame) && (ns < 1000000000U));
    out_.push_back(static_cast<std::uint8_t>(kFrameAt | (static_cast<unsigned>(tp) & 1U)));
    put32(s);
    put32(ns);
    put16(static_cast<std::uint16_t>(b.size()));
    out_.insert(out_.end(), b.begin(), b.end());
    engine_.frame_at(tp, s, ns, b.data(), b.size());
}

void Recorder::ticks(unsigned n) {
    while (n > 0U) {
        const unsigned step = (n > 64U) ? 64U : n;
        out_.push_back(static_cast<std::uint8_t>(kTicks | (step - 1U)));
        engine_.ticks(step);
        n -= step;
    }
}

void Recorder::setting(Setting which, std::uint8_t value) {
    out_.push_back(static_cast<std::uint8_t>(static_cast<unsigned>(kSetting) | static_cast<unsigned>(which)));
    out_.push_back(value);
    engine_.setting(which, value);
}

std::vector<std::uint8_t> Recorder::finish() {
    engine_.end();
    return out_;
}

}  // namespace ptpfuzz
