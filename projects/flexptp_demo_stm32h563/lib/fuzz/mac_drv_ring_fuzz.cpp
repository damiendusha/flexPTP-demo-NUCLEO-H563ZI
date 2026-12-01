// mac_drv.c's descriptor rings against the Ethernet DMA model, in any order the hardware allows.
//
// The ring tests pin each case that once went wrong on the board (NX-01, F61, F71, F81-F83); this
// runs every interleaving of the same events the fuzzer can reach, and checks each against a
// reference the driver must agree with exactly:
//
//   receive   every frame the DMA writes comes up once, in order, with its own length and bytes,
//             and its own timestamp or none; a context descriptor never comes up as a frame; and
//             when everything has been returned, the DMA owns the whole ring again
//   transmit  every frame is copied whole into its descriptor's buffer, a transmit is refused
//             only when the ring is full, and every requested timestamp reaches its callback
//             once, in order, with the time the MAC captured
//
// The interrupt is modelled as a single core has it: a DMA write that raises one (every receive;
// a transmit that asked for completion) leaves it pending, and it runs -- ETHHW_ProcessRx() then
// ETHHW_ProcessTx(), as ETHHW_ISR() does -- as soon as interrupts are unmasked. The input can mask
// them for a while, as a critical section or a slow ISR does, and can schedule a DMA write for
// the middle of the driver's own code, at its next __DMB(): the host shim's hook, the way the
// F83 test reached the handoff in ETHHW_RestoreRXDesc(). There the interrupt runs only if the
// driver has not masked it, which is what the hardware would do.
//
// Input: an RX ring length, a TX ring length, then steps, each an opcode byte -- the step in its
// low nibble, a flag or kind in its high one -- and its operands (mac_drv_ring_seeds.cpp writes
// them).
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <optional>
#include <vector>

#include "eth_model.hpp"
#include "fuzz_input.h"

extern "C" {
#include "mac_drv_internal.h"
extern std::uint32_t host_primask;   // the cmsis_compiler.h shim's PRIMASK
extern void (*host_dmb_hook)(void);  // and what runs at its __DMB()
void eth_model_tx_ts_cb(std::uint32_t ts_s, std::uint32_t ts_ns, void *tag);
}

namespace {

using ethmodel::EthModel;

// A failed check names itself, so a crash file says which promise the driver broke.
#define REQUIRE(cond)                                                                        \
    do {                                                                                     \
        if (!(cond)) {                                                                       \
            (void)std::fprintf(stderr, "mac_drv_ring_fuzz.cpp:%d: %s\n", __LINE__, #cond);   \
            std::abort();                                                                    \
        }                                                                                    \
    } while (0)

struct Frame {
    std::uint32_t seq;
    std::uint16_t len;
    bool stamped;
    bool stamp_known;  // false while its context descriptor is still the DMA's
    std::uint32_t ts_s, ts_ns;
};

struct Transmit {
    std::uint32_t tag;
    bool stamped;
    std::vector<std::uint8_t> bytes;
};

struct Stamp {
    std::uint32_t tag, ts_s, ts_ns;
};

// Each frame's bytes, from its sequence number: enough to tell any two apart.
std::vector<std::uint8_t> payload(std::uint32_t seq, std::uint16_t len) {
    std::vector<std::uint8_t> b(len);
    for (std::uint16_t i = 0; i < len; i++) {
        b[i] = static_cast<std::uint8_t>((seq * 131U) + (i * 7U) + (i >> 8U));
    }
    return b;
}

class Harness {
  public:
    Harness(std::uint16_t rx_len, std::uint16_t tx_len) : eth_(rx_len, tx_len) {}

    // ---- the DMA ----------------------------------------------------------------------------

    // One write the DMA could make now, if the ring lets it; kind as the step's operand.
    void dma(std::uint8_t kind, std::uint16_t len, std::uint32_t ts_s, std::uint32_t ts_ns) {
        ts_ns %= 1000000000U;
        len = static_cast<std::uint16_t>(1U + (len % EthModel::kBufSize));
        switch (kind % 5U) {
        case 0:  // a frame without a timestamp
            if (!pending_ && eth_.rx_writable(1)) {
                deliver(len, false, false, 0, 0);
            }
            break;
        case 1:  // a frame and its timestamp, written together
            if (!pending_ && eth_.rx_writable(2)) {
                deliver(len, true, true, ts_s, ts_ns);
            }
            break;
        case 2:  // a frame whose timestamp the DMA has not written yet
            if (!pending_ && eth_.rx_writable(1)) {
                deliver(len, true, false, 0, 0);
            }
            break;
        case 3:  // that timestamp, now -- the only receive write the DMA can make meanwhile
            if (pending_ && eth_.rx_writable(1)) {
                eth_.complete_pending_ts(ts_s, ts_ns);
                for (Frame &f : expected_rx_) {
                    if (f.stamped && !f.stamp_known) {
                        f.stamp_known = true;
                        f.ts_s = ts_s;
                        f.ts_ns = ts_ns;
                    }
                }
                pending_ = false;
                irq_pending_ = true;
            }
            break;
        case 4:  // the oldest transmit, done
        default:
            complete_tx(ts_s, ts_ns);
            break;
        }
    }

    // A context descriptor alone: not something the MAC writes on its own, but what the ring
    // holds if one is ever released while the DMA owns it. The driver must not deliver it.
    void stray_context(std::uint32_t ts_s, std::uint32_t ts_ns) {
        if (!pending_ && eth_.rx_writable(1)) {
            eth_.deliver_stray_context_descriptor(ts_s, ts_ns % 1000000000U);
            irq_pending_ = true;
        }
    }

    // ---- the interrupt ----------------------------------------------------------------------

    void set_masked(bool masked) {
        masked_ = masked;
        maybe_interrupt();
    }

    // What ETHHW_ISR() runs, if an interrupt is pending and nothing masks it.
    void maybe_interrupt() {
        if (irq_pending_ && !masked_ && (host_primask == 0U)) {
            irq_pending_ = false;
            isr();
        }
    }

    void isr() {
        process_rx();
        process_tx();
    }

    // A DMA write in the middle of the driver's next __DMB(), and the interrupt there if the
    // driver has left it unmasked.
    void at_next_barrier(std::uint8_t kind, std::uint16_t len, std::uint32_t ts_s, std::uint32_t ts_ns) {
        planned_ = Planned{kind, len, ts_s, ts_ns};
        s_self = this;
        host_dmb_hook = [] {
            Harness *h = s_self;
            if (!h->planned_) {
                return;
            }
            const Planned p = *h->planned_;
            h->planned_.reset();  // once, and not again from inside what runs here
            h->dma(p.kind, p.len, p.ts_s, p.ts_ns);
            h->maybe_interrupt();
        };
    }

    // ---- the driver, called as the firmware calls it ----------------------------------------

    void process_rx() {
        const std::size_t before = EthModel::rx_events().size();
        ETHHW_ProcessRx(eth_.eth());
        check_rx(before);
    }

    void process_tx() {
        const std::size_t before = EthModel::tx_ts_events().size();
        ETHHW_ProcessTx(eth_.eth());
        check_tx(before);
    }

    // What the receive callback answers: restored at once, or queued for the receive thread.
    void set_keep(bool keep) { EthModel::read_callback_result() = keep ? 0 : ETHHW_RET_RX_PROCESSED; }

    // The receive thread returning the oldest frames it holds, data descriptor then context.
    void thread_restore(unsigned n) {
        while ((n-- > 0U) && !kept_.empty()) {
            const ethmodel::RxEvent e = kept_.front();
            kept_.pop_front();
            ETHHW_RestoreRXDesc(e.bd);
            ETHHW_RestoreRXDesc(e.bd_ctx);
            maybe_interrupt();
        }
    }

    void transmit(std::uint16_t len, bool stamped) {
        if (masked_) {
            return;  // the network stack sends from a thread, with interrupts on
        }
        len = static_cast<std::uint16_t>(1U + (len % EthModel::kBufSize));
        const std::uint32_t tag = ++tx_tag_;
        Transmit t{tag, stamped, payload(tag ^ 0x80000000U, len)};
        const bool full = (outstanding_tx_.size() == eth_.tx_len());
        ETHHW_OptArg_TxTsCap arg{};
        arg.txTsCbPtr = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&eth_model_tx_ts_cb));
        arg.tag = tag;
        const bool sent = ETHHW_Transmit(eth_.eth(), t.bytes.data(), len,
                                         stamped ? ETHHW_TXOPT_CAPTURE_TS : ETHHW_TXOPT_NONE,
                                         stamped ? &arg : nullptr);
        REQUIRE(sent == !full);  // refused only when every descriptor is the DMA's
        if (sent) {
            outstanding_tx_.push_back(t);
        }
        maybe_interrupt();
    }

    // Many plain transmits, each done at once: how the 16-bit transmit counter reaches its wrap
    // in an input of a few kilobytes. Made as a jump rather than one by one -- at 65 536 a time,
    // the real thing ran three inputs a second -- and only while the ring is idle, where the two
    // are the same: what n plain transmits completed at once leave behind is the driver's sent
    // counter and next index moved on by n, and the model's completion cursor with them. The
    // descriptors they would have used are completed and unstamped either way, which neither
    // ETHHW_Transmit() nor ETHHW_ProcessTx() looks past. The acknowledged counter stays where
    // it is, as it does for plain frames: only a dispatched timestamp moves it.
    void burst(std::uint32_t n) {
        if (masked_ || !outstanding_tx_.empty() || !expected_stamps_.empty()) {
            return;
        }
        // The driver's state block, recovered as ETHHW_GetState() does: just below the RX ring.
        auto *state = reinterpret_cast<ETHHW_State *>(static_cast<std::uintptr_t>(eth_.eth()->DMACRDLAR)) - 1;
        state->txCntSent = static_cast<std::uint16_t>(state->txCntSent + n);
        state->nextTxDescIdx = static_cast<std::uint16_t>((state->nextTxDescIdx + n) % eth_.tx_len());
        eth_.skip_tx(n);
        tx_reaped_ += n;
    }

    // ---- the end of the input ---------------------------------------------------------------

    // Let everything finish -- the DMA, the interrupt, the receive thread -- and require that
    // nothing was lost on the way.
    void drain() {
        host_dmb_hook = nullptr;
        masked_ = false;
        while (!outstanding_tx_.empty()) {
            complete_tx(3, 4);
        }
        set_keep(false);
        // The pending timestamp's slot may be one the receive thread still holds; the DMA
        // writes it once the thread returns it. Rounds enough for that and what follows.
        for (int round = 0; round < 4; round++) {
            if (pending_ && eth_.rx_writable(1)) {
                dma(3, 0, 1, 2);
            }
            thread_restore(~0U);
            isr();
        }
        REQUIRE(expected_rx_.empty());        // every frame came up
        REQUIRE(kept_.empty());
        REQUIRE(expected_stamps_.empty());    // every requested timestamp reached its callback
        REQUIRE(eth_.rx_descs_owned_by_app() == 0);  // and the DMA has the whole ring back
    }

  private:
    struct Planned {
        std::uint8_t kind;
        std::uint16_t len;
        std::uint32_t ts_s, ts_ns;
    };

    void deliver(std::uint16_t len, bool stamped, bool stamp_known, std::uint32_t ts_s, std::uint32_t ts_ns) {
        const std::uint32_t seq = ++rx_seq_;
        const std::vector<std::uint8_t> bytes = payload(seq, len);
        if (!stamped) {
            eth_.deliver_frame(bytes.data(), len);
        } else if (stamp_known) {
            eth_.deliver_frame_ts(bytes.data(), len, ts_s, ts_ns);
        } else {
            eth_.deliver_frame_ts_pending(bytes.data(), len);
            pending_ = true;
        }
        expected_rx_.push_back(Frame{seq, len, stamped, stamp_known, ts_s, ts_ns});
        irq_pending_ = true;
    }

    void complete_tx(std::uint32_t ts_s, std::uint32_t ts_ns) {
        if (outstanding_tx_.empty() || !eth_.tx_outstanding()) {
            return;
        }
        const Transmit t = outstanding_tx_.front();
        outstanding_tx_.pop_front();
        // The frame as the DMA is about to send it: whole, in the buffer its descriptor names.
        const ETHHW_DescFull *bd = oldest_tx_descriptor();
        REQUIRE((bd->desc.DES2 & 0x3FFFU) == t.bytes.size());
        REQUIRE(std::memcmp(reinterpret_cast<const void *>(static_cast<std::uintptr_t>(bd->desc.DES0)),
                            t.bytes.data(), t.bytes.size()) == 0);
        ts_ns %= 1000000000U;
        eth_.complete_tx(t.stamped, ts_s, ts_ns);  // the MAC captures a timestamp only if asked
        tx_reaped_++;
        if (t.stamped) {
            expected_stamps_.push_back(Stamp{t.tag, ts_s, ts_ns});
            irq_pending_ = true;  // a stamped transmit asks for completion: IOC
        }
    }

    const ETHHW_DescFull *oldest_tx_descriptor() const {
        return eth_.tx_ring() + (tx_reaped_ % eth_.tx_len());
    }

    void check_rx(std::size_t before) {
        const auto &events = EthModel::rx_events();
        for (std::size_t i = before; i < events.size(); i++) {
            const ethmodel::RxEvent &e = events[i];
            REQUIRE(!expected_rx_.empty());          // nothing comes up that was not written
            const Frame f = expected_rx_.front();
            expected_rx_.pop_front();
            REQUIRE(e.size == f.len);
            const std::vector<std::uint8_t> bytes = payload(f.seq, f.len);
            REQUIRE(e.bytes == bytes);               // and in order, each its own
            REQUIRE(!f.stamped || f.stamp_known);    // not before its timestamp is written (NX-01)
            if (f.stamped) {
                REQUIRE((e.bd_ctx != nullptr) && (e.ts_s == f.ts_s) && (e.ts_ns == f.ts_ns));
            } else {
                REQUIRE((e.bd_ctx == nullptr) && (e.ts_s == 0U) && (e.ts_ns == 0U));
            }
            if (EthModel::read_callback_result() != ETHHW_RET_RX_PROCESSED) {
                kept_.push_back(e);
            }
        }
    }

    void check_tx(std::size_t before) {
        const auto &events = EthModel::tx_ts_events();
        for (std::size_t i = before; i < events.size(); i++) {
            REQUIRE(!expected_stamps_.empty());      // no timestamp nobody asked for, none twice
            const Stamp s = expected_stamps_.front();
            expected_stamps_.pop_front();
            REQUIRE((events[i].tag == s.tag) && (events[i].ts_s == s.ts_s) && (events[i].ts_ns == s.ts_ns));
        }
    }

    EthModel eth_;
    std::deque<Frame> expected_rx_;
    std::deque<ethmodel::RxEvent> kept_;
    std::deque<Transmit> outstanding_tx_;
    std::deque<Stamp> expected_stamps_;
    std::optional<Planned> planned_;
    std::uint32_t rx_seq_ = 0;
    std::uint32_t tx_tag_ = 0;
    std::uint32_t tx_reaped_ = 0;
    bool pending_ = false;
    bool masked_ = false;
    bool irq_pending_ = false;
    static Harness *s_self;
};

Harness *Harness::s_self = nullptr;

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    fuzz::Input in(data, size);
    const auto rx_len = static_cast<std::uint16_t>(2U + (in.u8() % 15U));  // 2..16
    const auto tx_len = static_cast<std::uint16_t>(2U + (in.u8() % 7U));   // 2..8
    host_primask = 0U;
    host_dmb_hook = nullptr;
    Harness h(rx_len, tx_len);

    while (!in.exhausted()) {
        // The low nibble chooses the step, the high one is its flag or kind.
        const std::uint8_t op = in.u8();
        switch ((op & 0x0FU) % 10U) {
        case 0: {  // the DMA writes
            const std::uint16_t len = in.u16();
            const std::uint32_t s = in.u32();
            const std::uint32_t ns = in.u32();
            h.dma(op >> 4U, len, s, ns);
            break;
        }
        case 1:
            h.stray_context(in.u32(), in.u32());
            break;
        case 2:  // the receive interrupt, whether or not anything raised it
            h.process_rx();
            break;
        case 3:
            h.process_tx();
            break;
        case 4:
            h.set_keep((op & 0x10U) != 0U);
            break;
        case 5:
            h.thread_restore(1U + (in.u8() % 4U));
            break;
        case 6: {
            const std::uint16_t len = in.u16();
            h.transmit(len, (op & 0x10U) != 0U);
            break;
        }
        case 7:
            h.set_masked((op & 0x10U) != 0U);
            break;
        case 8: {
            const std::uint16_t len = in.u16();
            const std::uint32_t s = in.u32();
            const std::uint32_t ns = in.u32();
            h.at_next_barrier(op >> 4U, len, s, ns);
            break;
        }
        case 9:
        default:
            h.burst(in.u16());
            break;
        }
        h.maybe_interrupt();
    }
    h.drain();
    host_dmb_hook = nullptr;
    host_primask = 0U;
    return 0;
}
