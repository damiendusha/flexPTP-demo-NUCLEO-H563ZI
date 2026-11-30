# Patches to ST's CMSIS-RTOS2 wrapper over ThreadX

One patch against `3b0b28a` (`v1.4.1` of `stm32-mw-cmsis-rtos-tx`), applied by the Bazel fetch:
`//bazel:repositories.bzl` lists it in the `patches` of the `new_git_repository` for
`@cmsis_rtos_threadx`. Found by the board's UBSan image, phase 7 of
[`docs/static_analysis_plan.md`](../../docs/static_analysis_plan.md). **Not filed upstream yet**: a
draft goes to the maintainer for review first.

| Patch | File | What it fixes |
|---|---|---|
| `0001-message-queue-exact-size` | `cmsis_os2.c` | ThreadX queues hold whole 32-bit words, so `osMessageQueueNew()` rounds a message's size up to a multiple of 4, and `osMessageQueuePut()` and `osMessageQueueGet()` then hand the caller's buffer straight to ThreadX, which copies whole words. For a message that is not a whole number of words, put read past the end of the sender's message and get **wrote past the end of the receiver's buffer**; and both read and wrote it as `ULONG`s, where the CMSIS-RTOS2 API promises nothing about its alignment. flexPTP's notification queue carries a 1-byte enum: each get wrote 3 bytes of the PTP task's stack beyond its local, and under `--features=ubsan_trap` the first put trapped on the misaligned load in `tx_queue_send()`. Now the real size of each such queue is recorded, and put and get copy through a word-aligned buffer, touching only the message's own bytes |

What it costs: a table of `RTOS2_MSG_SIZE_TABLE_LEN` (8) entries for queues whose message is not a
whole number of words -- creating a ninth fails rather than corrupting memory -- a scan of it on
each put and get, and a 64-byte buffer on the caller's stack when one is copied. Whole-word,
aligned messages, all of this firmware's but flexPTP's notification, go straight to ThreadX as
before.

Tested on the host, against the real kernel: `//projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo/test:test_message_queue`.
Without the patch its 1-byte case finds the receiver's guard bytes overwritten in a plain build,
and ASan reports the sender's over-read as a heap-buffer-overflow.

## Regenerating

From the working clone, `~/git/cmsis-rtos-tx-fixes`, branch `fix/message-queue-exact-size` off
the pin:

```bash
git -C ~/git/cmsis-rtos-tx-fixes format-patch --stdout --no-signature -1 fix/message-queue-exact-size \
    > patches/cmsis_rtos_threadx/0001-message-queue-exact-size.patch
```
