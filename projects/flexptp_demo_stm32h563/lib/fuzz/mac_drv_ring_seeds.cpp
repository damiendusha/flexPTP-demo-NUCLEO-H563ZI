// Seeds for mac_drv_ring_fuzz: each case the ring tests pin, as steps the fuzzer can then vary --
// frames with and without timestamps, a timestamp written late (NX-01), frames held by the
// receive thread (F61), a full ring (F81), a stray context descriptor (F71), DMA writes inside the
// driver's own handoff (F82, F83), the transmit ring full, and the 16-bit counter's wrap.
#include <cstdint>
#include <vector>

#include "seeds.h"

namespace {

class Steps {
  public:
    Steps(std::uint8_t rx_len, std::uint8_t tx_len) : b_{static_cast<std::uint8_t>(rx_len - 2U),
                                                           static_cast<std::uint8_t>(tx_len - 2U)} {}

    enum Dma : std::uint8_t { kPlain = 0, kStamped = 1, kStampLate = 2, kStampNow = 3, kTxDone = 4 };

    Steps &dma(Dma kind, std::uint16_t len = 64, std::uint32_t s = 1764547200U, std::uint32_t ns = 500U) {
        op(0, kind);
        put16(len);
        put32(s);
        put32(ns);
        return *this;
    }
    Steps &stray(std::uint32_t s = 1764547200U, std::uint32_t ns = 7U) {
        op(1, 0);
        put32(s);
        put32(ns);
        return *this;
    }
    Steps &process_rx() { return op(2, 0); }
    Steps &process_tx() { return op(3, 0); }
    Steps &keep(bool on) { return op(4, on ? 1 : 0); }
    Steps &restore(std::uint8_t n) {
        op(5, 0);
        b_.push_back(static_cast<std::uint8_t>(n - 1U));
        return *this;
    }
    Steps &transmit(std::uint16_t len, bool stamped) {
        op(6, stamped ? 1 : 0);
        put16(len);
        return *this;
    }
    Steps &mask(bool on) { return op(7, on ? 1 : 0); }
    Steps &at_barrier(Dma kind, std::uint16_t len = 64, std::uint32_t s = 1764547201U, std::uint32_t ns = 900U) {
        op(8, kind);
        put16(len);
        put32(s);
        put32(ns);
        return *this;
    }
    Steps &burst(std::uint16_t n) {
        op(9, 0);
        put16(n);
        return *this;
    }

    std::vector<std::uint8_t> bytes() const { return b_; }

  private:
    Steps &op(std::uint8_t step, std::uint8_t high) {
        b_.push_back(static_cast<std::uint8_t>((static_cast<unsigned>(high) << 4U) | step));
        return *this;
    }
    void put16(std::uint16_t v) {
        b_.push_back(static_cast<std::uint8_t>(v >> 8U));
        b_.push_back(static_cast<std::uint8_t>(v & 0xFFU));
    }
    void put32(std::uint32_t v) {
        put16(static_cast<std::uint16_t>(v >> 16U));
        put16(static_cast<std::uint16_t>(v & 0xFFFFU));
    }
    std::vector<std::uint8_t> b_;
};

}  // namespace

int main(int argc, char **argv) {
    using D = Steps;
    std::vector<fuzz::Seed> seeds;

    seeds.push_back({"frames_with_and_without_timestamps",
                     Steps(8, 4).dma(D::kPlain, 60).dma(D::kStamped, 90).dma(D::kPlain, 1514)
                         .process_rx().dma(D::kStamped, 86).process_rx().bytes()});

    seeds.push_back({"timestamp_written_late",   // NX-01
                     Steps(8, 4).dma(D::kStampLate, 90).process_rx().process_rx()
                         .dma(D::kStampNow).process_rx().bytes()});

    seeds.push_back({"thread_holds_frames",      // F61, and the context slot it holds (F82)
                     Steps(6, 4).keep(true).dma(D::kStamped).dma(D::kPlain).dma(D::kStamped)
                         .process_rx().dma(D::kStampLate).process_rx().restore(1).restore(1)
                         .dma(D::kStampNow).process_rx().restore(4).bytes()});

    {   // F81: the ring filled while the interrupt could not run, then all of it at once
        Steps s(4, 2);
        s.mask(true);
        for (int i = 0; i < 4; i++) {
            s.dma(D::kPlain, static_cast<std::uint16_t>(64 + i));
        }
        s.mask(false);
        seeds.push_back({"ring_filled_while_masked", s.bytes()});
    }

    seeds.push_back({"stray_context_descriptor", // F71
                     Steps(8, 4).stray().dma(D::kPlain).stray().process_rx().bytes()});

    seeds.push_back({"dma_writes_inside_the_handoff",  // F83: at the restore's barrier, masked
                     Steps(8, 4).keep(true).dma(D::kStamped).process_rx()
                         .at_barrier(D::kStamped).restore(1).at_barrier(D::kStampLate).restore(1)
                         .dma(D::kStampNow).bytes()});

    seeds.push_back({"transmit_completes_inside_transmit",  // the interrupt at Transmit's barrier
                     Steps(8, 4).transmit(100, true).at_barrier(D::kTxDone).transmit(60, true)
                         .dma(D::kTxDone).process_tx().bytes()});

    {   // the transmit ring full, refused, then freed
        Steps s(8, 2);
        s.transmit(64, true).transmit(64, false).transmit(64, true).dma(D::kTxDone)
            .transmit(64, true).dma(D::kTxDone).dma(D::kTxDone);
        seeds.push_back({"transmit_ring_full", s.bytes()});
    }

    seeds.push_back({"transmit_counter_wraps",   // F42's 16-bit counter, across its wrap
                     Steps(4, 4).burst(65533).transmit(64, true).transmit(64, true).transmit(64, true)
                         .dma(D::kTxDone).dma(D::kTxDone).mask(true).dma(D::kTxDone).mask(false).bytes()});

    return fuzz::seeds_main(argc, argv, seeds);
}
