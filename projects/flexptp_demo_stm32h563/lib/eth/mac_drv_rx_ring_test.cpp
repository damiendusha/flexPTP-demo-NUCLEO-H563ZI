/* Characterisation tests for the receive descriptor path in mac_drv.c.
 *
 * These pin the behaviour of the CURRENT, hardware-verified driver so that the NetX Duo
 * driver written in S5b has a behavioural spec to be checked against, rather than a code
 * sample to be copied. Where a test corresponds to a finding, it says so: those are the
 * cases that were once wrong on real hardware and cost real time.
 */

#include <gtest/gtest.h>

#include <unistd.h>

#include <csignal>
#include <cstring>
#include <numeric>
#include <optional>
#include <vector>

#include "eth_model.hpp"

using ethmodel::EthModel;

extern "C" {
extern std::uint32_t host_primask;    // the cmsis_compiler.h shim's PRIMASK
extern void (*host_dmb_hook)(void);   // and what runs at its __DMB()
}

namespace {

std::vector<std::uint8_t> make_frame(std::uint16_t len, std::uint8_t seed = 0) {
    std::vector<std::uint8_t> f(len);
    std::iota(f.begin(), f.end(), seed);
    return f;
}

class RxRing : public ::testing::Test {
  protected:
    void SetUp() override { eth_.emplace(8, 4); }
    std::optional<EthModel> eth_;
};

}  // namespace

TEST_F(RxRing, DeliversASingleFrameOnce) {
    auto frame = make_frame(64);
    eth_->deliver_frame(frame.data(), frame.size());

    ETHHW_ProcessRx(eth_->eth());

    ASSERT_EQ(EthModel::rx_events().size(), 1u);
    EXPECT_EQ(EthModel::rx_events()[0].size, 64u);
    EXPECT_EQ(std::memcmp(EthModel::rx_events()[0].payload, frame.data(), 64), 0);
}

TEST_F(RxRing, ZeroesTheTimestampWhenTheFrameHasNone) {
    /* ts_s/ts_ns are only assigned when a context descriptor carried a timestamp, but the
     * receive thread copies them out unconditionally. Left uninitialised, an untimestamped
     * frame hands the stack's contents up as a plausible-looking time -- the same class of
     * trap as F59's NaN printing as "0.0000". */
    auto frame = make_frame(64);
    eth_->deliver_frame(frame.data(), frame.size());

    ETHHW_ProcessRx(eth_->eth());

    ASSERT_EQ(EthModel::rx_events().size(), 1u);
    EXPECT_EQ(EthModel::rx_events()[0].ts_s, 0u);
    EXPECT_EQ(EthModel::rx_events()[0].ts_ns, 0u);
    EXPECT_EQ(EthModel::rx_events()[0].bd_ctx, nullptr);
}

TEST_F(RxRing, PairsAFrameWithItsContextDescriptorTimestamp) {
    auto frame = make_frame(80);
    eth_->deliver_frame_ts(frame.data(), frame.size(), 0x1234u, 987654321u);

    ETHHW_ProcessRx(eth_->eth());

    ASSERT_EQ(EthModel::rx_events().size(), 1u);
    const auto &e = EthModel::rx_events()[0];
    EXPECT_EQ(e.size, 80u);
    EXPECT_EQ(e.ts_s, 0x1234u);
    EXPECT_EQ(e.ts_ns, 987654321u);
    EXPECT_NE(e.bd_ctx, nullptr) << "the context descriptor must be reported so the thread "
                                    "can restore it too";
}

TEST_F(RxRing, DoesNotDeliverAFrameWhoseTimestampHasNotArrivedYet) {
    /* Finding NX-01.
     *
     * TSA on the data descriptor says "a context descriptor follows carrying this frame's
     * timestamp". It does not say the DMA has written it yet, and the databook permits the
     * data descriptor to be released first. ST's own HAL tests the context descriptor's OWN
     * bit and breaks out of its drain loop when it is still set -- "timestamp context
     * descriptor is not ready, exit and retry later" (stm32h5xx_hal_eth.c:1146).
     *
     * Reading it anyway does not produce an obviously wrong answer, which is what makes it
     * dangerous: an armed descriptor holds DES0 = bufAddr, a large plausible nanosecond
     * value, and the servo has no way to tell it from a real one. The F59 shape.
     *
     * Nothing must be delivered here. The frame is not lost -- the descriptor stays
     * application-owned and unmarked, so the backward scan picks it up next time. */
    auto frame = make_frame(80);
    eth_->deliver_frame_ts_pending(frame.data(), frame.size());

    ETHHW_ProcessRx(eth_->eth());

    EXPECT_EQ(EthModel::rx_events().size(), 0u)
        << "a frame was delivered with a timestamp the MAC had not written yet -- this is NX-01";
}

TEST_F(RxRing, DeliversTheFrameOnceTheContextDescriptorArrives) {
    /* The other half of NX-01: deferring must be a retry, not a drop. */
    auto frame = make_frame(80);
    eth_->deliver_frame_ts_pending(frame.data(), frame.size());
    ETHHW_ProcessRx(eth_->eth());
    ASSERT_EQ(EthModel::rx_events().size(), 0u);

    eth_->complete_pending_ts(0x2222u, 123456789u);
    ETHHW_ProcessRx(eth_->eth());

    ASSERT_EQ(EthModel::rx_events().size(), 1u) << "the deferred frame was never picked up";
    const auto &e = EthModel::rx_events()[0];
    EXPECT_EQ(e.size, 80u);
    EXPECT_EQ(e.ts_s, 0x2222u);
    EXPECT_EQ(e.ts_ns, 123456789u);
    EXPECT_NE(e.bd_ctx, nullptr);
}

TEST_F(RxRing, DoesNotReadTheNextFrameAsATimestamp) {
    /* The third branch of NX-01, and the one mutation testing caught me leaving untested:
     * checking that the context slot is application-owned is not sufficient, because an
     * ordinary frame in that slot is application-owned too.
     *
     * Built by pending a TSA frame and then letting a normal frame land in the slot its
     * context descriptor would have used -- so the descriptor after the TSA one is owned by
     * us, and is emphatically not a context descriptor. Without the CTXT test the driver
     * reads that frame's DES0/DES1 as a time AND swallows the frame, because it steps
     * bd_next past it. Both halves are asserted. */
    auto stamped = make_frame(80, 0);
    auto ordinary = make_frame(64, 100);
    eth_->deliver_frame_ts_pending(stamped.data(), stamped.size());
    eth_->deliver_frame(ordinary.data(), ordinary.size());

    ETHHW_ProcessRx(eth_->eth());

    ASSERT_EQ(EthModel::rx_events().size(), 2u)
        << "the following frame was consumed as if it were a context descriptor";

    const auto &first = EthModel::rx_events()[0];
    EXPECT_EQ(first.size, 80u);
    EXPECT_EQ(first.ts_ns, 0u) << "another frame's descriptor was read as a timestamp";
    EXPECT_EQ(first.ts_s, 0u);
    EXPECT_EQ(first.bd_ctx, nullptr);

    EXPECT_EQ(EthModel::rx_events()[1].size, 64u);
    EXPECT_EQ(static_cast<const std::uint8_t *>(EthModel::rx_events()[1].payload)[0], 100);
}

TEST_F(RxRing, WaitsForAContextSlotTheReceiveThreadStillHolds) {
    /* The fourth case of NX-01. Application-owned is not the same as written.
     *
     * Under a flood the receive thread falls behind, and the DMA comes round the ring onto
     * descriptors the thread has not returned yet. A timestamped frame can land in the last free
     * slot with its context slot, the next one, still queued with the thread. That slot is
     * application-owned and so looks written, but it holds an older frame. The DMA is waiting
     * for it back so it can write the timestamp there.
     *
     * Taking that slot as written delivered the frame unstamped (strayTsa). It also orphaned the
     * timestamp the DMA wrote into the slot once the thread let it go (strayCtx). Those two
     * counts came back equal under every flood. */
    EthModel::read_callback_result() = 0;  // queued, as rx_thread does: restored later

    // Four timestamped frames fill the ring, and the thread takes all four.
    for (std::uint8_t i = 0; i < 4; i++) {
        auto f = make_frame(80, i);
        eth_->deliver_frame_ts(f.data(), f.size(), 1u, 100u + i);
    }
    ETHHW_ProcessRx(eth_->eth());
    ASSERT_EQ(EthModel::rx_events().size(), 4u);

    // It has finished three, and still holds the fourth, in slots 6 and 7.
    for (int i = 0; i < 3; i++) {
        ETHHW_RestoreRXDesc(EthModel::rx_events()[i].bd);
        ETHHW_RestoreRXDesc(EthModel::rx_events()[i].bd_ctx);
    }
    const ethmodel::RxEvent held = EthModel::rx_events()[3];
    EthModel::clear_events();
    EthModel::read_callback_result() = 0;

    // A frame without a timestamp moves the pairs along by one. So the timestamped frame that
    // takes slot 5 needs slot 6 for its context descriptor, and slot 6 is the one still held.
    auto plain = make_frame(64, 10);
    eth_->deliver_frame(plain.data(), plain.size());
    for (std::uint8_t i = 0; i < 2; i++) {
        auto f = make_frame(80, static_cast<std::uint8_t>(20 + i));
        eth_->deliver_frame_ts(f.data(), f.size(), 2u, 200u + i);
    }
    auto late = make_frame(90, 30);
    eth_->deliver_frame_ts_pending(late.data(), late.size());

    std::uint32_t stray_tsa_before = 0;
    ETHHW_GetRxCtxCounters(nullptr, nullptr, &stray_tsa_before);

    ETHHW_ProcessRx(eth_->eth());

    std::uint32_t stray_tsa_after = 0;
    ETHHW_GetRxCtxCounters(nullptr, nullptr, &stray_tsa_after);
    ASSERT_EQ(EthModel::rx_events().size(), 3u)
        << "the frame in slot 5 was delivered while its context slot still held another frame";
    EXPECT_EQ(stray_tsa_after, stray_tsa_before);

    // The thread lets the held frame go, and the DMA writes the timestamp where it was waiting.
    ETHHW_RestoreRXDesc(held.bd);
    ETHHW_RestoreRXDesc(held.bd_ctx);
    eth_->complete_pending_ts(3u, 300u);

    ETHHW_ProcessRx(eth_->eth());

    ASSERT_EQ(EthModel::rx_events().size(), 4u) << "the frame that waited was never delivered";
    const auto &e = EthModel::rx_events()[3];
    EXPECT_EQ(e.size, 90u);
    EXPECT_EQ(e.ts_s, 3u);
    EXPECT_EQ(e.ts_ns, 300u);
    EXPECT_EQ(e.bd_ctx, eth_->rx_ring() + 6);
}

TEST_F(RxRing, DoesNotMistakeAStrayContextDescriptorForAFrame) {
    /* A context descriptor carries CTXT and no length. Delivered as if it were a frame it
     * becomes a zero-length "packet" handed to the stack, and its buffer address is never
     * meaningful. Skipping it is not enough on its own -- it must also be returned to the
     * DMA, or the ring quietly loses a descriptor every time one appears (the F71 lesson). */
    eth_->deliver_stray_context_descriptor(0x3333u, 555u);

    ETHHW_ProcessRx(eth_->eth());

    EXPECT_EQ(EthModel::rx_events().size(), 0u)
        << "a context descriptor was delivered upward as a frame";
    EXPECT_TRUE(eth_->rx_ring()[0].desc.DES3 & ETH_DMARXNDESCRF_OWN)
        << "the stray context descriptor was skipped but not returned to the DMA";
}

TEST_F(RxRing, DoesNotRedeliverAFrameStillInFlight) {
    /* Finding F61, measured at 57% of all frames under ordinary PTP traffic.
     *
     * The OWN bit alone cannot distinguish "newly received" from "already queued": it stays
     * clear from the moment the MAC writes the frame until the receive thread restores the
     * descriptor, and ETHHW_ProcessRx() runs from the ISR, which can re-enter that window
     * freely. ETHHW_DescExt.inFlight is what closes it.
     *
     * Returning 0 from the read callback is what the real rx_thread does -- "I have queued
     * it, I will restore it later" -- which is precisely the window under test. */
    EthModel::read_callback_result() = 0;

    auto frame = make_frame(100);
    eth_->deliver_frame(frame.data(), frame.size());

    ETHHW_ProcessRx(eth_->eth());
    ASSERT_EQ(EthModel::rx_events().size(), 1u);

    // A second ISR arriving before the thread has restored the descriptor.
    ETHHW_ProcessRx(eth_->eth());
    EXPECT_EQ(EthModel::rx_events().size(), 1u)
        << "frame re-delivered while still in flight -- this is F61";
}

TEST_F(RxRing, AcceptsTheFrameAgainOnlyAfterTheDescriptorIsRestored) {
    EthModel::read_callback_result() = 0;

    auto frame = make_frame(100);
    eth_->deliver_frame(frame.data(), frame.size());
    ETHHW_ProcessRx(eth_->eth());
    ASSERT_EQ(EthModel::rx_events().size(), 1u);

    // The thread returns the descriptor to the DMA; inFlight clears with it.
    ETHHW_RestoreRXDesc(EthModel::rx_events()[0].bd);
    EXPECT_EQ(EthModel::rx_events()[0].bd->ext.inFlight, 0u);

    // A fresh frame in the same slot is delivered normally.
    eth_->deliver_frame(frame.data(), frame.size());
    ETHHW_ProcessRx(eth_->eth());
    EXPECT_EQ(EthModel::rx_events().size(), 2u);
}

TEST_F(RxRing, RestoringADescriptorRearmsItForTheDma) {
    auto frame = make_frame(64);
    eth_->deliver_frame(frame.data(), frame.size());
    EthModel::read_callback_result() = 0;
    ETHHW_ProcessRx(eth_->eth());

    ETHHW_DescFull *bd = EthModel::rx_events()[0].bd;
    ETHHW_RestoreRXDesc(bd);

    EXPECT_TRUE(bd->desc.DES3 & ETH_DMARXNDESCRF_OWN) << "ownership returned to the DMA";
    EXPECT_TRUE(bd->desc.DES3 & ETH_DMARXNDESCRF_BUF1V) << "buffer marked valid again";
    EXPECT_EQ(bd->desc.DES0, bd->ext.bufAddr) << "buffer address restored from the extension";
}

TEST_F(RxRing, RestoringWritesTheTailPointerToRestartTheEngine) {
    /* Finding F71. Returning ownership is not enough to restart a receive engine that has
     * already given up: on reaching a descriptor the application still owns, the DMA raises
     * RBU and suspends, and only a tail-pointer write makes it look again. DMACRDTPR was
     * written once at init and never touched, so one momentary ring exhaustion killed
     * reception permanently.
     *
     * This asserts the driver performs the write. It cannot prove the engine restarts --
     * the model has no RBU semantics, and that half stays on the bench. */
    auto frame = make_frame(64);
    eth_->deliver_frame(frame.data(), frame.size());
    EthModel::read_callback_result() = 0;
    ETHHW_ProcessRx(eth_->eth());

    eth_->eth()->DMACRDTPR = 0xDEADBEEFu;  // poison, so we can see the write happen
    ETHHW_RestoreRXDesc(EthModel::rx_events()[0].bd);
    EXPECT_EQ(eth_->eth()->DMACRDTPR, 0u) << "tail pointer not rewritten -- this is F71";
}

namespace {
std::uint32_t g_primask_at_handoff = 0xFFFFFFFFu;
}  // namespace

TEST_F(RxRing, HoldsInterruptsOffWhileItRestoresADescriptor) {
    /* Restoring is two stores, OWN and inFlight, and a receive interrupt between them goes wrong
     * in either order. Marker first, and it delivers the old frame again (F61). Ownership first,
     * and the DMA can write a new frame into the descriptor in between; the interrupt for it
     * then finds it marked as already queued and passes over it, and nothing comes back for it.
     * On the board, under ptp_flood, that filled the ring and stopped reception for good.
     *
     * What the host can see is the interrupt mask at the barrier inside the handoff. That the
     * DMA and the interrupt really do race there is the bench's to show. */
    EthModel::read_callback_result() = 0;
    auto frame = make_frame(64);
    eth_->deliver_frame(frame.data(), frame.size());
    ETHHW_ProcessRx(eth_->eth());
    ASSERT_EQ(EthModel::rx_events().size(), 1u);

    g_primask_at_handoff = 0xFFFFFFFFu;
    host_dmb_hook = [] { g_primask_at_handoff = host_primask; };
    ETHHW_RestoreRXDesc(EthModel::rx_events()[0].bd);
    host_dmb_hook = nullptr;

    EXPECT_EQ(g_primask_at_handoff, 1u) << "interrupts were enabled in the middle of the handoff";
    EXPECT_EQ(host_primask, 0u) << "the restore left interrupts disabled";
}

TEST_F(RxRing, LeavesInterruptsMaskedForACallerThatHadMaskedThem) {
    /* Saved and restored, not simply re-enabled: a caller that already holds interrupts off must
     * still hold them off afterwards. */
    EthModel::read_callback_result() = 0;
    auto frame = make_frame(64);
    eth_->deliver_frame(frame.data(), frame.size());
    ETHHW_ProcessRx(eth_->eth());
    ASSERT_EQ(EthModel::rx_events().size(), 1u);

    host_primask = 1U;
    ETHHW_RestoreRXDesc(EthModel::rx_events()[0].bd);
    EXPECT_EQ(host_primask, 1u) << "the restore re-enabled interrupts its caller had masked";
    host_primask = 0U;
}

TEST_F(RxRing, RestoreIgnoresANullDescriptor) {
    // ETHHW_ProcessRx() passes bd_ctx unconditionally, and it is NULL for untimestamped
    // frames. The null guard is load-bearing on every non-PTP frame the board receives.
    ETHHW_RestoreRXDesc(nullptr);
    SUCCEED();
}

TEST_F(RxRing, DrainsSeveralFramesInArrivalOrder) {
    for (std::uint8_t i = 0; i < 4; i++) {
        auto frame = make_frame(64, i);
        eth_->deliver_frame(frame.data(), frame.size());
    }

    ETHHW_ProcessRx(eth_->eth());

    ASSERT_EQ(EthModel::rx_events().size(), 4u);
    for (std::uint8_t i = 0; i < 4; i++) {
        EXPECT_EQ(static_cast<const std::uint8_t *>(EthModel::rx_events()[i].payload)[0], i)
            << "frame " << int(i) << " delivered out of order";
    }
}

TEST_F(RxRing, DrainsAFullRingAndReturns) {
    /* Every descriptor filled before the interrupt runs: the DMA has stopped on the oldest, and
     * every one needs processing. The scan back for the oldest had no bound, so this went round
     * the ring for ever inside the receive interrupt. Found on the board by the UBSan image
     * (phase 7 of docs/static_analysis_plan.md), whose slower code let ptp_flood fill the ring.
     * A hang is a failure here, not a test timeout: the alarm ends the process with a reason. */
    struct sigaction sa {};
    sa.sa_handler = [](int) {
        static const char msg[] = "ETHHW_ProcessRx() did not return on a full ring\n";
        (void)!write(STDERR_FILENO, msg, sizeof msg - 1);
        _exit(1);
    };
    sigaction(SIGALRM, &sa, nullptr);

    for (std::uint16_t i = 0; i < eth_->rx_len(); i++) {
        auto frame = make_frame(64, static_cast<std::uint8_t>(i));
        eth_->deliver_frame(frame.data(), frame.size());
    }
    ASSERT_EQ(eth_->rx_descs_owned_by_app(), eth_->rx_len());

    alarm(5);
    ETHHW_ProcessRx(eth_->eth());
    alarm(0);

    ASSERT_EQ(EthModel::rx_events().size(), eth_->rx_len());
    for (std::uint16_t i = 0; i < eth_->rx_len(); i++) {
        EXPECT_EQ(static_cast<const std::uint8_t *>(EthModel::rx_events()[i].payload)[0], static_cast<std::uint8_t>(i))
            << "frame " << int(i) << " delivered out of order";
    }
}

TEST_F(RxRing, DrainsARingWithOneDescriptorFree) {
    /* The other side of the bound above: all but one descriptor filled, so the scan back also
     * takes ringLen - 1 steps, but here the current descriptor is the free one the DMA is
     * waiting on, and the oldest is the one after it. */
    for (std::uint16_t i = 0; i + 1U < eth_->rx_len(); i++) {
        auto frame = make_frame(64, static_cast<std::uint8_t>(i));
        eth_->deliver_frame(frame.data(), frame.size());
    }

    ETHHW_ProcessRx(eth_->eth());

    ASSERT_EQ(EthModel::rx_events().size(), eth_->rx_len() - 1u);
    for (std::uint16_t i = 0; i + 1U < eth_->rx_len(); i++) {
        EXPECT_EQ(static_cast<const std::uint8_t *>(EthModel::rx_events()[i].payload)[0], static_cast<std::uint8_t>(i))
            << "frame " << int(i) << " delivered out of order";
    }
}
