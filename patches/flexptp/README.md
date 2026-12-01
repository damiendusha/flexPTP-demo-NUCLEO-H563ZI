# flexPTP patches

Sixteen patches against `fe4b071` (`RC1.0-26`), applied **by the Bazel fetch**.

`//bazel/repositories.bzl` lists them in the `patches` attribute of the `new_git_repository`
for `@flexptp`, so they are part of fetching the dependency: the patched tree is what lands in
the repository cache, keyed by content. Nothing has to be applied by hand, and there is no
working tree that can be pristine, patched, or neither.

**Each is filed upstream, or drafted for it, and is deleted as its pull request merges.** They
are here because the firmware needs them now, not because they belong here.

## Contents

| Patch | PR | File | What it fixes | Verified on RC1.0-26 |
|---|---|---|---|---|
| `0001-u1-gm-clock-identity-byte-order` | [#20](https://github.com/epagris/flexPTP/pull/20), open | `msg_utils.c` | The Announce body is the only place a clock identity is byte-swapped on receive. That inverts the BMCA tie-break between two masters, and a remote master's identity displays reversed | Master clock ID `00a0c9fffe2621e4`, both firmwares |
| `0006-u6-pdelay-pcb-comment` | [#26](https://github.com/epagris/flexPTP/pull/26), open | `nsd_lwip.c` | Comment only: the PDelay pcbs are receive-only | Suite unchanged |
| `0008-u8-delay-resp-interval` | [#36](https://github.com/epagris/flexPTP/pull/36), open; fixes [#30](https://github.com/epagris/flexPTP/issues/30) | `master.c` | A Delay_Resp echoes the Delay_Req's `logMessagePeriod` (0x7F) instead of carrying `logMinDelayReqInterval`, so a ptp4l slave logs `ignore bogus delay request interval 2^127`. `PTP_LOGPER_SYNCMATCHED` (127, the same bit pattern) is mapped to the Sync interval | ptp4l warnings 1 → 0, delreq period 0 and `match` |
| `0009-u9-teardown-unlock` | [#34](https://github.com/epagris/flexPTP/pull/34), open | `nsd_lwip.c` | `unreg_task_ptp()`'s shutdown branch compares a non-negative enum with `-1`, which a short-enum ABI (arm-none-eabi) makes always false, so GCC deletes the branch; where it is live it returns holding the lwIP core lock, which stops the whole stack | two `flexptp stop`/start cycles, 0% ping loss, PTP resyncs |
| `0010-u10-chained-pbufs` | [#35](https://github.com/epagris/flexPTP/pull/35), open | `nsd_lwip.c` | Both receive paths pass `p->len`, the first pbuf's length, so a chained PTP message reaches flexPTP truncated | at `PBUF_POOL_BUFSIZE` 96 and 64: no master → SLAVE within 458 ns / 114 ns |
| `0011-u11-teardown-order` | [#39](https://github.com/epagris/flexPTP/pull/39), open | `task_ptp.c` | `unreg_task_ptp()` deleted the message queues before clearing `sPTP_operating`, left the handles dangling, and `ptp_transmit_timestamp_cb()` checked nothing -- a late TX timestamp was posted into freed memory; and it `vTaskDelete()`d the PTP task wherever it was, so a lock it held stayed held. Now: stop accepting work first, have the task stop where it holds nothing, then delete | host: `teardown_test` 3/3 (2 fail without); board: `stopstart_busy`, `stopstart_flood`, `stopstart_load` |
| `0012-u12-rx-length-version` | [#38](https://github.com/epagris/flexPTP/pull/38), open | `msg_utils.c`, `task_ptp.c` | Nothing compared the received length or `versionPTP` with the header: a short datagram was parsed partly from the previous message's bytes, a PTPv1 message as PTPv2. Now dropped in `ptp_receive_enqueue()` | host: `rx_validation_test` U12 5/5 (all fail without); board: `fuzz` |
| `0013-u13-slave-parent-only` | [#37](https://github.com/epagris/flexPTP/pull/37), open | `bmca.c`, `slave.c`, `ptp_types.h` | The slave took Sync, Follow_Up and Delay_Resp from any sender, and ignored a new Sync while waiting for a Follow_Up. Now: the selected master's port only (recorded from its Announce header), and a new Sync restarts the cycle | host: `rx_validation_test` U13 5/5 (all fail without); board: `fuzz` |
| `0014-u14-notification-fifo-length` | [#40](https://github.com/epagris/flexPTP/pull/40), open | `task_ptp.c` | Every producer pushes an item, then a notification, onto a notification FIFO of 16 shared by four FIFOs of 58 between them. A burst that leaves the PTP task behind fills it while an item FIFO has room: the item goes in, its notification is lost, and the task takes every later item late, for good -- a received message, once traffic is slow, past its TTL. A ThreadX board stopped answering Pdelay_Req after a flood and never recovered. Now the notification FIFO is as long as the four | host: `notification_test` 1/1 (fails without); board: `gptp_flood`, `master_flood` on ThreadX, which fail without |
| `0015-u15-timestamp-unsigned-shifts` | [#42](https://github.com/epagris/flexPTP/pull/42), open | `ptp_defs.h`, `msg_utils.c` | Writing and reading a timestamp shifts signed values into their sign bit -- `FLEXPTP_htonl()` on the `int32_t` nanoseconds, `<< 16` on the `int64_t` seconds -- which is undefined behaviour on nearly every timestamp. GCC produces the right bytes anyway, so nothing ever looked wrong; UBSan found it. Now shifted as `uint32_t` and `uint64_t` | host: `byte_order_test` 3/3, which under UBSan fails without it, as do `notification_test` and `rx_validation_test`; in a plain build all pass either way. Board: identical code but for register allocation in the two functions |
| `0016-u16-cli-remove-handles` | [#41](https://github.com/epagris/flexPTP/pull/41), open | `cli_cmds.c`, `ptp_core.c`, `kalman_filter.c`, `pid_controller.c`, `debug_servo.c` | When flexPTP stops it removes its CLI commands by loop index rather than by the handles it kept, so it removes whatever sits at positions 0..N of the application's table and leaves its own; the Kalman and debug servos do the same, and with a CLI whose handles are positions the order matters too, within a module and across them. Now by handle, last registered first, and the servo before the core. Both firmwares define `CLI_REMOVE_CMD` since 2026-11-29, which this fix is what makes safe: a stop now leaves 6 commands of 26 — the application's and the port's — and a start restores each once (HIL `stopstart`) | host: `cli_hooks_test` 2/2 (both fail without: a stop leaves 8 entries for 2, a restart 27 for 20) |
| `0017-u17-tsprint-year-boundary` | [#43](https://github.com/epagris/flexPTP/pull/43), open | `timeutils.c` | `tsPrint()`, behind the `time` command, moved to the next year only when the remainder was *more* than a year, so the first second of three years in four stayed in the year before as day 366 or 367; no month holds that day, and the uninitialised `month` was printed: 2025-01-01 00:00:00 as `367-01-2024 00:00:0`. Found by the survey of the code under `-w` (`tools/ci/vendored_warnings.py`), as `-Wmaybe-uninitialized`. Now `>=`, and `month` starts at 0 | host: `date_print_test`, 17 dates against `date -u`; 6 print wrongly without it. Board: `time` agrees with `time ns` on both firmwares; a year boundary cannot be reached there, the time being the master's |
| `0018-u18-ntohll-memcpy` | not filed yet; drafted, branch `fix/u18-ntohll-memcpy` | `format_utils.c` | `FLEXPTP_ntohll()` built the swapped bytes in `unsigned char out[8]` and returned `*(uint64_t *)out`: a read misaligned for a `uint64_t`, and an aliasing violation. The array happened to land 8-byte aligned and the M33 loads a word-aligned doubleword anyway, so nothing showed -- until the checked image's stack canary moved it, and the UBSan trap GCC compiled in its place halted the board at the first PTP message. Found by phase 7 of `docs/static_analysis_plan.md`. Now `memcpy()` into a `uint64_t` | board: the checked images pass S8, and trapped without it; the release images are byte-identical with it. Host: `byte_order_test` pins the value, and passes either way -- the host's layout hides the defect |
| `0019-u19-logi2ms-range` | not filed yet; drafted, branch `fix/u19-logi2ms-range` | `format_utils.c` | `ptp_logi2ms()` indexed its table of periods with a `logMessageInterval` straight off the wire -- an Announce's when the master changes, a Sync's -- and no check: outside -6..3 it read past the table, up to 244 bytes either way. On the board the table is in flash, so the read does not fault; it returns a neighbouring constant as the master's announce period, so its receipt timeout. And 4, a 16 s interval -- the default profiles' range, and flexPTP's own `PTP_LOGPER_MAX` -- read the table's terminating zero: a timeout of nothing, the master lost two heartbeats after each Announce. Found by the fuzzer (phase 8 of `docs/static_analysis_plan.md`), on an interval of 38. Now clamped to the table, which gains the 16 s entry | host: `rx_validation_test`'s two `U19_*` tests fail without it in a plain build -- with a master whose Announces give 16 s the slave completes 0 cycles of 10, at an interval of 5 one of 5 -- and under `--config=asan` UBSan reports the index; the fuzzer's input, kept as `ptp_engine_fuzz`'s `crashes/u19_announce_interval_38`, fails its replay under `--config=asan` |
| `0020-u20-time-arithmetic-wraps` | not filed yet; drafted, branch `fix/u20-time-arithmetic-wraps` | `timeutils.c`, `slave.c` | flexPTP keeps time as `int64_t` nanoseconds, about 292 years either way, but a received timestamp carries 48-bit seconds: one far enough in the future overflowed `nsI()`'s product and the sums `addTime()`, `subTime()` and the slave's skew make of such values -- signed overflow, undefined behaviour, four sites in five minutes of fuzzing. Now the sums and products are done in `uint64_t` and converted back, which gives the bits the signed instructions do: every in-range result is unchanged, an out-of-range one is wrong but defined. The skew subtracts in `double` | host: `time_arith_test`, whose out-of-range cases fail under `--config=asan` without it (UBSan, `timeutils.c:54`) and pass in a plain build either way, as U15's do; the fuzzer's input, `crashes/u20_timestamp_2e40_seconds`, fails its replay under `--config=asan` |
| `0021-u21-hextoclkid-sixteen-digits` | not filed yet; drafted, branch `fix/u21-hextoclkid-sixteen-digits` | `clock_utils.c` | `hextoclkid()`, behind `ptp master prefer <clockid>`, placed hex digit i at bit 4i with nothing stopping it at the sixteen digits a clock identity has, so a seventeenth shifted a `uint64_t` by 64: undefined behaviour from a line anyone at the console can type -- on x86 the shift wraps and the digit lands in the first byte. Now at most sixteen are read. Found by fuzzing the console (phase 8) | host: `clock_id_parse_test`, whose long case fails without it in a plain build (x86 shifts modulo 64) and under `--config=asan` UBSan reports the shift; the fuzzer's input, `console_fuzz`'s `crashes/u21_clock_id_seventeen_digits`, fails its replay under `--config=asan` |

`0001` is no longer only ours: another flexPTP user, Michael (`emb4fun`), reproduced it
independently with two flexPTP masters in [issue #32](https://github.com/epagris/flexPTP/issues/32)
and folded it into their [PR #33](https://github.com/epagris/flexPTP/pull/33). If #33 merges first,
it carries this fix and the patch goes then.

## Merged, and gone from here

The other five of the seven filed after reviewing `RC1.0-17` are in `RC1.0-26`. Each was checked
rather than assumed: `0004`, `0005` and `0007` reverse-apply cleanly, i.e. landed verbatim; `0002`
and `0003` landed with comments trimmed, and the code was read to confirm both functional halves
are there. All five were then re-tested on the board against upstream's code.

| Patch | PR | Fix | Re-verified on RC1.0-26 |
|---|---|---|---|
| `0002-u2-logid-config-bit` | [#21](https://github.com/epagris/flexPTP/pull/21) | logid stored; `CONFIG_LOG_ALL` derived | Round trip `0xbf`, record accepted, flags restored |
| `0003-u3-locked-log-prefix` | [#25](https://github.com/epagris/flexPTP/pull/25) | No orphan `[LOG-LCKD]` | 0 orphans in 25 s |
| `0004-u4-p2p-8023-dest-sticky` | [#24](https://github.com/epagris/flexPTP/pull/24) | Custom 802.3 destinations recomputed | gPTP → defp2p: 233 primary, 47 peer-delay |
| `0005-u5-stale-pbuf-tx-cb` | [#22](https://github.com/epagris/flexPTP/pull/22) | Untag the pbuf | `ptp.drop_txts` 0 under a 120 s flood |
| `0007-u7-transport-type-reset` | [#23](https://github.com/epagris/flexPTP/pull/23) | `ptp transport` resets the engine | Exercised by the U4 test |

The survivors keep their numbers. The number is how a patch is referred to in commits, the
review and the PR tables, so a gap is cheaper than renaming.

**`0002` was two changes on purpose.** Fixing the semicolon alone is worse than leaving the bug:
the `logid` bit then reaches a record that `ptp_load_config()` rejects wholesale, taking the
profile, clock offset and priorities with it and reporting the configuration as corrupt. That
was measured on the board, not reasoned about.

**`0007` was why `0004` was testable.** gPTP is the only preset that is natively 802.3, so the
only route to "802.3 with no custom destination" is the transport switch — which did not work.

## Host tests

[`test/`](test) runs flexPTP's real engine on the host -- its own sources, patched exactly as the
firmware fetches them -- with a fake port and network-stack driver (`fake_port.c`):

| Test | Mode | What it proves |
|---|---|---|
| `rx_validation_test` | flexPTP's own OS-less mode, driven synchronously against a simulated ptp4l-like master | U12 and U13: ten interference patterns, each placed before a Sync and between it and its Follow_Up, each checked by completed cycles, by Syncs accepted (exactly the master's), and by no clock step; three positive controls, including 2.0 and 2.1 version bytes and padded frames. U19: a master announcing a 16 s interval keeps its slave, and intervals past either end of the table are read inside it |
| `ptp_engine_fuzz` | OS-less, the engine fed whatever the fuzzer makes (phase 8, [`tools/fuzz`](../../tools/fuzz/README.md)) | As a test, it replays the seed corpus -- sessions recorded against the same simulated master -- and `fuzz/ptp_engine_fuzz/crashes/`, the input of each crash the fuzzer found, since fixed: U19's and U20's. `ptp_engine_replay_test` checks the seeds reach their recorded states and none depends on what ran before it |
| `notification_test` | OS-less, gPTP profile, a link peer sending Pdelay_Req | U14: the task starved while heartbeats and the peer's frames arrive, then running again: every later Pdelay_Req must be answered at once, with its own sequenceId; and the same with no starvation, as the control |
| `byte_order_test` | OS-less, the timestamp codec alone | U15: nanosecond values either side of 2^23 and a seconds value whose last wire byte is `0xe0`, round-tripped and checked byte for byte. It needs UBSan to fail without the fix (`--config=asan`): a plain build gets the right bytes either way |
| `cli_hooks_test` | OS-less, with `CLI_REG_CMD` and `CLI_REMOVE_CMD` over a command table that behaves like `lib/cli/cli.c` (`fake_cli.h`) | U16: a stop removes exactly flexPTP's commands -- between an application command registered before them and one after, both of which survive -- and a restart registers each once |
| `time_arith_test` | OS-less, the time arithmetic alone | U20: in-range times exact, and a timestamp of 2^40 - 1 and of 2^48 - 1 seconds, and sums past `int64_t`, giving the two's-complement result. It needs UBSan to fail without the fix (`--config=asan`), as U15's test does |
| `clock_id_parse_test` | OS-less, `hextoclkid()` alone | U21: a clock identity in string order and either case, stopping at the first character that is not hex, and digits past the sixteenth ignored |
| `console_fuzz` | this project's CLI (`lib/cli/cli.c`) with flexPTP's commands registered on it, the RTOS stubbed for one thread (phase 8) | As a test, it replays its seeds and `fuzz/console_fuzz/crashes/`: U21's. `console_uut_test` checks the console is wired, and stopping flexPTP must leave the CLI's table empty (U16) |
| `date_print_test` | OS-less, `tsPrint()` alone | U17: the first and last second of every year in a four-year block and of 2025 to 2028, a leap day, two ordinary dates, each against `date -u`, with a canary past the 20 bytes `tsPrint()` is given |
| `teardown_test` | flexPTP's FreeRTOS binding on FreeRTOS's POSIX port, with an "electric fence" heap that makes freed memory inaccessible | U11: a TX timestamp after the stop touches no deleted queue; a stop while the PTP task is inside a log line leaves no lock held; three stop/start cycles leak nothing |

```bash
bazel test //patches/flexptp/test:all
```

Each fix's tests fail without it, and only its own: run them against a flexPTP checkout that lacks
a patch with `--override_repository`. From the working clone's branches:

```bash
C=~/git/flexPTP-fixes
git -C $C checkout series/rc26~11     # everything but 0011-0021
bazel test --override_repository=flexptp=$C //patches/flexptp/test:all   # 9 targets fail: 20 tests, the seed check, and the console's two at U16's check
git -C $C checkout series/rc26~8      # everything but 0014-0021
bazel test --override_repository=flexptp=$C //patches/flexptp/test:all   # 7 fail: U14's, U16's (and the console's two), U17's, U19's and U21's
git -C $C checkout series/rc26~7      # everything but 0015-0021 -- UBSan is what fails U15 and U20
bazel test --features=ubsan --override_repository=flexptp=$C //patches/flexptp/test:all   # 12 targets fail: UBSan stops eight at their first report -- U15's in six, U20's and U21's -- and U16's and U17's fail
git -C $C checkout series/rc26~6      # everything but 0016-0021
bazel test --override_repository=flexptp=$C //patches/flexptp/test:all   # 6 fail: U16's three, U17's, U19's and U21's
git -C $C checkout series/rc26~5      # everything but 0017-0021
bazel test --override_repository=flexptp=$C //patches/flexptp/test:all   # 3 fail: U17's, U19's and U21's
git -C $C checkout series/rc26~4      # everything but 0018-0021 -- U18 shows only on the board
bazel test --override_repository=flexptp=$C //patches/flexptp/test:all   # 2 fail: U19's and U21's
git -C $C checkout series/rc26~2      # everything but 0020 and 0021 -- UBSan is what fails U20
bazel test --features=ubsan --override_repository=flexptp=$C //patches/flexptp/test:all   # 4 fail: U20's two and U21's two, each test and its fuzz replay
git -C $C checkout series/rc26~1      # everything but 0021
bazel test --override_repository=flexptp=$C //patches/flexptp/test:all   # 1 fails: clock_id_parse_test (x86 wraps the shift); under --features=ubsan, its replay too
git -C $C checkout series/rc26        # all of it
bazel test --features=ubsan --override_repository=flexptp=$C //patches/flexptp/test:all   # all pass
```

Every count above was measured on 2026-12-01. The seed check, `ptp_engine_fuzz_seeds_test`, fails
whenever the engine answers the simulated master differently -- without U12 and U13 here -- because
its seeds are sessions with the engine; after a patch that changes what flexPTP sends, rewrite them
(`bazel run //patches/flexptp/test:ptp_engine_fuzz_seeds`). The console target and its wiring test
fail wherever U16 is missing, at their own check that stopping flexPTP empties the CLI's table.

Each PR branch on its own (`fix/u11-…` to `fix/u17-…`, one commit on bare `fe4b071`) passes its
own tests and fails the others'. It also fails the two slave controls in `rx_validation_test`,
`SlavesToTheMasterAndCompletesEveryCycle` and `FollowsABetterMasterWhenOneAppears`: without `0001`
a remote master's clock identity is byte-reversed on receive (U1, #20), so the BMCA records the
wrong grandmaster. `fe4b071` plus `0001` alone passes both. So the controls are U1's regression
test too.

The clone needs the `REPO.bazel` and `BUILD.bazel` described in
[`tools/upstream/README.md`](../../tools/upstream/README.md).

## Order

**A stack, applied in the listed order.** Several touch the same files (`nsd_lwip.c` three times,
`task_ptp.c` three times), so each patch is generated against the tree the patches before it
leave, not against bare `fe4b071`: every hunk then applies at its exact line, with no offset and
no fuzz. Bazel's patcher, unlike `git apply`,
does not tolerate drift, and an offset that `patch` forgives today is a failure after the next
edit.

The pull requests stay independent. Each fix is also a branch of its own, one commit off
`fe4b071`, and the stack is the same thirteen changes cherry-picked in order onto branch
`series/rc26` in the working clone. `git patch-id --stable` matches each series commit to its PR
branch, so what the firmware builds is what would be filed.

Verified with plain `patch -p1`, since Bazel's applier is closer to that than to `git apply`:

```bash
git clone --shared https://github.com/epagris/flexPTP.git /tmp/fp && git -C /tmp/fp checkout fe4b071
for p in patches/flexptp/*.patch; do patch -d /tmp/fp -p1 --no-backup-if-mismatch < "$p" | grep -E 'offset|fuzz|FAILED' && echo "DRIFT in $p"; done
```

## Regenerating

The patches are `git format-patch` output, so each carries its own commit message — which is
where the evidence lives. They are generated from the `series/rc26` stack in the upstream working
clone, one per commit, oldest first:

```bash
C=~/git/flexPTP-fixes
names=(0001-u1-gm-clock-identity-byte-order 0006-u6-pdelay-pcb-comment 0008-u8-delay-resp-interval
       0009-u9-teardown-unlock 0010-u10-chained-pbufs 0011-u11-teardown-order
       0012-u12-rx-length-version 0013-u13-slave-parent-only 0014-u14-notification-fifo-length
       0015-u15-timestamp-unsigned-shifts 0016-u16-cli-remove-handles 0017-u17-tsprint-year-boundary
       0018-u18-ntohll-memcpy)
i=0; for c in $(git -C $C rev-list --reverse fe4b071..series/rc26); do
    git -C $C format-patch --stdout --no-signature -1 "$c" > "patches/flexptp/${names[i]}.patch"; i=$((i+1))
done
```

A fix edited on its PR branch is cherry-picked onto the series again, and every patch after it
regenerated: their context depends on it.

Regenerate from the branch, never by hand-editing the patch file, and never with
`git diff -- <file>` from a tree carrying other changes: that silently swallows them, which is
how the old `0002` first shipped with temporary instrumentation folded in.

## When a pull request merges

Delete the patch, drop its line from `//bazel/repositories.bzl` and its `exports_files` entry,
and bump the pin. Rebase `series/rc26` onto the new pin and regenerate the patches after it: they
were generated against a tree that had the merged one applied, and upstream may have trimmed it.
Then check the fix really is in the new revision rather than assuming, the way `RC1.0-17` was
checked:

```bash
git -C /tmp/fp apply -R --check patches/flexptp/0001-u1-gm-clock-identity-byte-order.patch  # clean == present
```

A patch that no longer applies but is still listed is worse than no patch at all.
