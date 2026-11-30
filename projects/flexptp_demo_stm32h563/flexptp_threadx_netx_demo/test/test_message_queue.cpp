/* Message queues through ST's CMSIS-RTOS2 wrapper, against a REAL ThreadX kernel.
 *
 * ThreadX queues hold whole 32-bit words. The wrapper rounded a message's size up to a
 * multiple of 4 and handed the caller's buffer straight to ThreadX, which copies whole words:
 * a 1-byte message was read 4 bytes at a time from the sender's buffer and written 4 bytes at a
 * time into the receiver's, past the end of both, and as a ULONG from wherever the buffer was.
 * flexPTP's notification queue carries exactly that, a 1-byte enum; the board's UBSan image
 * trapped on the misaligned load (phase 7 of docs/static_analysis_plan.md). The fix is
 * patches/cmsis_rtos_threadx/0001.
 *
 * The over-write is visible in any build, as the guard bytes below. The over-read is not,
 * except to ASan, which these also run under (--config=asan), and the misaligned access only
 * to UBSan, likewise.
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

extern "C" {
#include "cmsis_os2.h"
#include "tx_api.h"
}

extern "C" {
/* See test_rtos_context.cpp: these just have to link. */
uint32_t SystemCoreClock = 250000000U;
uint32_t host_fake_ipsr = 0U;
}

namespace {

constexpr std::uint8_t kGuard = 0xAA;

TEST(MessageQueue, AOneByteMessageTouchesNothingButItsByte) {
    osMessageQueueId_t q = osMessageQueueNew(4, 1, nullptr);
    ASSERT_NE(q, nullptr);

    // Sent from a 1-byte allocation of its own, so that a read past it is ASan's to see.
    std::unique_ptr<std::uint8_t> sent(new std::uint8_t(0x5C));
    ASSERT_EQ(osMessageQueuePut(q, sent.get(), 0, 0), osOK);

    // Received into a byte with guards either side, and at an odd address.
    struct {
        std::uint8_t before[3];
        std::uint8_t msg;
        std::uint8_t after[3];
    } recv;
    std::memset(&recv, kGuard, sizeof recv);
    ASSERT_EQ(osMessageQueueGet(q, &recv.msg, nullptr, 0), osOK);

    EXPECT_EQ(recv.msg, 0x5C);
    for (std::uint8_t b : recv.before) {
        EXPECT_EQ(b, kGuard) << "written before the receiver's buffer";
    }
    for (std::uint8_t b : recv.after) {
        EXPECT_EQ(b, kGuard) << "written past the receiver's buffer";
    }
    EXPECT_EQ(osMessageQueueDelete(q), osOK);
}

TEST(MessageQueue, AWholeWordMessageArrivesIntactThroughUnalignedBuffers) {
    osMessageQueueId_t q = osMessageQueueNew(4, 8, nullptr);
    ASSERT_NE(q, nullptr);

    alignas(4) std::uint8_t out[9] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
    ASSERT_EQ(osMessageQueuePut(q, out + 1, 0, 0), osOK);

    alignas(4) std::uint8_t in[10];
    std::memset(in, kGuard, sizeof in);
    ASSERT_EQ(osMessageQueueGet(q, in + 1, nullptr, 0), osOK);

    EXPECT_EQ(std::memcmp(in + 1, out + 1, 8), 0);
    EXPECT_EQ(in[0], kGuard);
    EXPECT_EQ(in[9], kGuard);
    EXPECT_EQ(osMessageQueueDelete(q), osOK);
}

TEST(MessageQueue, ReportsTheMessageSizeAskedFor) {
    osMessageQueueId_t q = osMessageQueueNew(4, 1, nullptr);
    ASSERT_NE(q, nullptr);
    EXPECT_EQ(osMessageQueueGetMsgSize(q), 1u);
    EXPECT_EQ(osMessageQueueDelete(q), osOK);
}

TEST(MessageQueue, RefusesAShortMessageQueueItCannotTrackAndFreesTheSlotOnDelete) {
    // The wrapper keeps the real size of each queue whose message is not a whole number of
    // words in a table of RTOS2_MSG_SIZE_TABLE_LEN (8 by default). One more is refused, rather
    // than created to read and write past its messages.
    std::vector<osMessageQueueId_t> queues;
    for (int i = 0; i < 8; i++) {
        osMessageQueueId_t q = osMessageQueueNew(2, 3, nullptr);
        ASSERT_NE(q, nullptr) << "queue " << i;
        queues.push_back(q);
    }
    EXPECT_EQ(osMessageQueueNew(2, 3, nullptr), nullptr);

    // A whole-word queue needs no entry, so it is still created.
    osMessageQueueId_t whole = osMessageQueueNew(2, 4, nullptr);
    EXPECT_NE(whole, nullptr);
    EXPECT_EQ(osMessageQueueDelete(whole), osOK);

    EXPECT_EQ(osMessageQueueDelete(queues.back()), osOK);
    queues.pop_back();
    osMessageQueueId_t again = osMessageQueueNew(2, 3, nullptr);
    EXPECT_NE(again, nullptr);
    queues.push_back(again);

    for (osMessageQueueId_t q : queues) {
        EXPECT_EQ(osMessageQueueDelete(q), osOK);
    }
}

/* --- kernel bring-up, as in test_rtos_context.cpp ----------------------------------------- */

int g_result = 1;

void test_main(void *arg) {
    (void)arg;
    g_result = RUN_ALL_TESTS();
    std::exit(g_result);  // tx_kernel_enter() never returns
}

}  // namespace

int main(int argc, char **argv) {
    ::testing::InitGoogleTest(&argc, argv);
    if (osKernelInitialize() != osOK) {
        (void)std::fprintf(stderr, "osKernelInitialize() failed\n");
        return 2;
    }
    osThreadAttr_t attr{};
    attr.name = "tests";
    attr.stack_size = 32768;
    attr.priority = osPriorityNormal;
    if (osThreadNew(test_main, nullptr, &attr) == nullptr) {
        (void)std::fprintf(stderr, "could not create the test thread\n");
        return 2;
    }
    osKernelStart();  // does not return
    return 2;
}
