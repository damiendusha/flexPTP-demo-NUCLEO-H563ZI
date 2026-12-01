# Upstreaming

Fixes for dependencies live in a working clone of the dependency, one branch per fix, and are
filed from there. Until a fix merges, the firmware carries it as a patch in `//patches/flexptp`,
applied by the Bazel fetch; see [`patches/flexptp/README.md`](../../patches/flexptp/README.md).

## The flexPTP fixes

Twenty-one. U1–U7 are branches off `494e644` (`RC1.0-17`), filed on 2026-09-10. U8–U17 are branches
off the current pin `fe4b071` (`RC1.0-26`); U8–U10 were filed on 2026-11-26, U11–U13 on 2026-11-27,
after the tests below, and U14, found while testing them, the same day. U15, found on 2026-11-28 by
running the host tests under UBSan, U16, found the same day while fixing this project's own CLI
handle removal, and U17, found on 2026-11-28 by compiling flexPTP without its `-w`
(`tools/ci/vendored_warnings.py`), were filed on 2026-11-29 as #41-#43, after each draft was
reviewed. U18, found on 2026-11-30 by the board's checked image (phase 7 of
[`docs/static_analysis_plan.md`](../../docs/static_analysis_plan.md)), is drafted and not yet filed;
so are U19 and U20, found on 2026-12-01 by fuzzing flexPTP's receive path (phase 8), and U21, by
fuzzing the console the same day.
Each is one commit, independent of the others, so they can be reviewed, merged or rejected
in any combination. Full analysis and evidence in
[`docs/flexptp_upstream_review.md`](../../docs/flexptp_upstream_review.md).

| | Branch | PR | Status (2026-11-29) | What it fixes |
|---|---|---|---|---|
| U1 | `fix/u1-gm-clock-identity-byte-order` | [#20](https://github.com/epagris/flexPTP/pull/20) | **open** | A remote master's clock identity is byte-reversed, and the BMCA compares two byte conventions |
| U2 | `fix/u2-logid-config-bit` | [#21](https://github.com/epagris/flexPTP/pull/21) | merged, comments trimmed | The `logid` flag is never stored, and storing it would make `ptp_load_config()` discard the whole record |
| U3 | `fix/u3-locked-log-prefix` | [#25](https://github.com/epagris/flexPTP/pull/25) | merged, comments trimmed | `[LOG-LCKD]` prints every Sync with no message behind it |
| U4 | `fix/u4-p2p-8023-dest-sticky` | [#24](https://github.com/epagris/flexPTP/pull/24) | merged | A custom P2P 802.3 destination survives a profile change |
| U5 | `fix/u5-stale-pbuf-tx-cb` | [#22](https://github.com/epagris/flexPTP/pull/22) | merged | Recycled pbufs inherit `tx_cb` and get spurious hardware TX timestamps |
| U6 | `fix/u6-pdelay-pcb-comment` | [#26](https://github.com/epagris/flexPTP/pull/26) | **open** | Comment: the PDelay pcbs are receive-only |
| U7 | `fix/u7-transport-type-reset` | [#23](https://github.com/epagris/flexPTP/pull/23) | merged | `ptp transport` does not re-init the driver, so the switch silently does not take effect |
| U8 | `fix/u8-delay-resp-interval` | [#36](https://github.com/epagris/flexPTP/pull/36) | **open** | Fixes [#30](https://github.com/epagris/flexPTP/issues/30): a Delay_Resp echoes the Delay_Req's 0x7F instead of carrying `logMinDelayReqInterval` |
| U9 | `fix/u9-teardown-unlock` | [#34](https://github.com/epagris/flexPTP/pull/34) | **open** | `unreg_task_ptp()`'s lwIP shutdown branch is compiled out on a short-enum ABI, and where it is live it returns holding the core lock |
| U10 | `fix/u10-chained-pbufs` | [#35](https://github.com/epagris/flexPTP/pull/35) | **open** | A chained pbuf reaches flexPTP truncated to its first segment |
| U11 | `fix/u11-teardown-order` | [#39](https://github.com/epagris/flexPTP/pull/39) | **open** | `unreg_task_ptp()` deletes the queues before it stops accepting work, so a late TX timestamp is posted into freed memory; and deletes the PTP task wherever it is, so a lock it holds stays held |
| U12 | `fix/u12-rx-length-version` | [#38](https://github.com/epagris/flexPTP/pull/38) | **open** | A received message is parsed whatever its length and version: a 1-byte datagram is a "Sync" built from the previous message's bytes |
| U13 | `fix/u13-slave-parent-only` | [#37](https://github.com/epagris/flexPTP/pull/37) | **open** | The slave takes Sync, Follow_Up and Delay_Resp from any sender: one foreign Sync per cycle stops synchronisation |
| U14 | `fix/u14-notification-fifo` | [#40](https://github.com/epagris/flexPTP/pull/40) | **open** | The notification FIFO is shorter than the four FIFOs it notifies for: a burst strands items without notifications, and the PTP task then takes every later item late, a received one past its TTL -- for good. A ThreadX board stopped answering Pdelay_Req after a flood |
| U15 | `fix/u15-timestamp-unsigned-shifts` | [#42](https://github.com/epagris/flexPTP/pull/42) | **open** | Writing and reading a timestamp shifts signed values into their sign bit: `FLEXPTP_htonl()` on the `int32_t` nanoseconds overflows for any value of 2^23 or more, and the `int64_t` seconds shift for half of all received timestamps. Undefined behaviour that GCC compiles to the right bytes, found by UBSan; on the board the fix changes register allocation only |
| U16 | `fix/u16-cli-remove-handles` | [#41](https://github.com/epagris/flexPTP/pull/41) | **open** | When flexPTP stops it removes its CLI commands by loop index rather than by the handles it kept, so it removes whatever sits at positions 0..N of the application's table and leaves its own; the Kalman and debug servos do the same, and with a CLI whose handles are positions the order matters too, within a module and across them. Now by handle, last registered first, and the servo before the core |
| U17 | `fix/u17-tsprint-year-boundary` | [#43](https://github.com/epagris/flexPTP/pull/43) | **open** | `tsPrint()`, behind the `time` command, prints the first second of three years in four as the previous year, day 366 or 367, and an uninitialised month: `>` where `>=` is meant in its year split |
| U18 | `fix/u18-ntohll-memcpy` | -- | **held**, drafted, not filed | `FLEXPTP_ntohll()` reads a char array through a `uint64_t` pointer: misaligned for a `uint64_t`, and an aliasing violation. It worked by luck of layout until the checked image's stack canary moved the array, and the UBSan trap GCC compiled in place of the load halted the board at the first PTP message. Now `memcpy()`; the release images are byte-identical with it |
| U19 | `fix/u19-logi2ms-range` | -- | **held**, drafted, not filed | `ptp_logi2ms()` indexes its table of periods with an Announce's or a Sync's `logMessageInterval`, unchecked: outside -6..3 it reads past the table, and 4 -- a 16 s interval, within the default profiles' range and flexPTP's own `PTP_LOGPER_MAX` -- reads its terminating zero, so a master announcing every 16 s is timed out two heartbeats after each Announce. Now clamped to the table, which gains the 16 s entry. Found by the fuzzer |
| U20 | `fix/u20-time-arithmetic-wraps` | -- | **held**, drafted, not filed | Time is `int64_t` nanoseconds, about 292 years either way; a received timestamp's 48-bit seconds reach nine million years, so a far-future one overflows `nsI()` and the sums `addTime()`, `subTime()` and the skew make: signed overflow, undefined behaviour. Now done in `uint64_t` and converted back, the bits the signed instructions give, so in-range results are unchanged. Found by the fuzzer, four sites in five minutes |
| U21 | `fix/u21-hextoclkid-sixteen-digits` | -- | **held**, drafted, not filed | `hextoclkid()`, behind `ptp master prefer <clockid>`, places hex digit i at bit 4i without stopping at a clock identity's sixteen digits, so a seventeenth shifts a `uint64_t` by 64: undefined behaviour from the console, and on x86 a wrong identity. Now at most sixteen are read. Found by fuzzing the console |

Every one is verified on a NUCLEO-H563ZI, most with a before/after measurement rather than an
argument -- except U17's boundary itself, which the board cannot be put at: its time is the
master's. U17 is measured on the host, and on the board shown to print an ordinary date right.
U7 was found while testing U4 — and is why U4's negative case was untestable, because
the only way to reach 802.3 without the gPTP preset is the transport switch that U7 repairs.

Five of the first seven are merged in `RC1.0-26` (`fe4b071`); #20 and #26 are open and
mergeable. Those two and U8–U17 are carried as `//patches/flexptp` until they land.

U11–U17 have host tests that run flexPTP's real engine: `//patches/flexptp/test`, described in
[`patches/flexptp/README.md`](../../patches/flexptp/README.md#host-tests). Each fix's tests fail
without it and pass with it -- U15's under UBSan, since its defect is undefined behaviour that GCC
happens to compile correctly; U12 and U13 also have the HIL `fuzz` scenario, U11 `stopstart_busy`,
and U14 `gptp_flood` and `master_flood`, which with `--elf` also read flexPTP's queues over SWD.

U8 came from issue #30, which upstream's `9eefd95` did not fix (it changes the Delay_Req, not the
Delay_Resp). U9 and U10 came from an August branch of this repository that was never merged; it
carried a third driver change, a guard against an 802.3 runt underflowing `p->len - 14`, which was
dropped because lwIP's `ethernet_input()` already discards any frame of 14 bytes or less before the
hook that would see it.

#20 has outside support. Another flexPTP user, Michael (`emb4fun`), reproduced it independently in
[issue #32](https://github.com/epagris/flexPTP/issues/32): with two flexPTP masters the one with
the *larger* clock identity won the election, and with #20 the smaller one correctly does. Their
[PR #33](https://github.com/epagris/flexPTP/pull/33) carries #20's change verbatim, credits it, and
adds a separate fix (`ptp_slave_reset()` before `ptp_slave_enable()`).

The PR branches for #20 and #26 on the fork are left at their original `494e644` base -- GitHub
reports both as mergeable, so force-pushing would only churn the review. The patches are generated
instead from the local `series/rc26` branch: all twelve carried fixes cherry-picked in order onto
`RC1.0-26`, so each patch's context is exactly the tree it is applied to (see
[`patches/flexptp/README.md`](../../patches/flexptp/README.md#order)).

## Filing them

```bash
tools/upstream/file_flexptp_prs.sh --dry-run     # show exactly what would be filed
tools/upstream/file_flexptp_prs.sh               # ask before each PR, then file it
tools/upstream/file_flexptp_prs.sh --only u9     # just one
```

**One at a time, and nothing happens without a `y`.** No branch is pushed and no PR is opened
until that specific PR is confirmed; `q` stops the run and leaves anything already filed alone.
A branch that already has a PR from the fork is detected and skipped, so the script is safe to
re-run; if GitHub cannot be asked, the run stops rather than risk a duplicate.

The PR body is the commit message body verbatim — it was written to explain the defect, the
mechanism and the measurement, which is what the PR has to say anyway.

Requires `gh` authenticated with `repo` scope and a fork you can push to:

```bash
git -C ~/git/flexPTP-fixes remote add fork https://github.com/<you>/flexPTP.git
```

| Variable | Default |
|---|---|
| `FLEXPTP_CLONE` | `~/git/flexPTP-fixes` |
| `FLEXPTP_UPSTREAM` | `epagris/flexPTP` |
| `FLEXPTP_BASE` | `master` |
| `FLEXPTP_FORK_REMOTE` | `fork` |

## Building the firmware against the working clone

`--override_repository` points the build at the clone without touching the pin in
`//bazel:repositories.bzl`, so the checked-in build stays reproducible while a fix is in
progress:

```bash
bazel build --override_repository=flexptp=$HOME/git/flexPTP-fixes //projects/...
```

The clone needs two files Bazel requires and upstream does not have — a `REPO.bazel` marker and
a copy of `//bazel:flexptp.BUILD` as `BUILD.bazel`. Put both in `.git/info/exclude` in the
clone, where they cannot be committed to a fix branch or show up in `git status`. Watch for
`MODULE.bazel` and `MODULE.bazel.lock` too: Bazel writes them into the overridden directory,
and one of them reached a fix branch before this note existed.

## The Bazel module fixes

Two of the modules the build takes from BCR are patched through `single_version_override` in
`MODULE.bazel`, each patch with a README saying why: [`patches/cppcheck`](../../patches/cppcheck/README.md)
and [`patches/aspect_rules_lint`](../../patches/aspect_rules_lint/README.md). Both fixes belong
upstream: cppcheck's in BCR, whose overlay builds it, and rules_lint's in
[bazel-contrib/rules_lint](https://github.com/bazel-contrib/rules_lint). Drafts are kept here
until they are filed; nothing in them is pushed.

| | Upstream | Draft | Status (2026-11-29) |
|---|---|---|---|
| cppcheck's overlay: `std.cfg` beside the binary, every check linked | [bazel-central-registry](https://github.com/bazelbuild/bazel-central-registry), as `cppcheck@2.20.0.bcr.1` | [`bcr/cppcheck-2.20.0.bcr.1.patch`](bcr/cppcheck-2.20.0.bcr.1.patch), description [`bcr/cppcheck-2.20.0.bcr.1.md`](bcr/cppcheck-2.20.0.bcr.1.md) | **held**, drafted and reviewed, not filed |
| rules_lint's clang-tidy aspect: drop GCC's analyzer options | [bazel-contrib/rules_lint](https://github.com/bazel-contrib/rules_lint) | [`rules_lint/0001-clang-tidy-gcc-analyzer.patch`](rules_lint/0001-clang-tidy-gcc-analyzer.patch), description [`rules_lint/0001-clang-tidy-gcc-analyzer.md`](rules_lint/0001-clang-tidy-gcc-analyzer.md) | **held**, drafted and reviewed, not filed |
| rules_lint's cppcheck aspect: pass the target's defines | [bazel-contrib/rules_lint](https://github.com/bazel-contrib/rules_lint), after [rules_lint#1120](https://github.com/bazel-contrib/rules_lint/pull/1120) | [`rules_lint/0002-cppcheck-defines.patch`](rules_lint/0002-cppcheck-defines.patch), description [`rules_lint/0002-cppcheck-defines.md`](rules_lint/0002-cppcheck-defines.md) | **held**, drafted and reviewed, not filed; waits on #1120 |

The cppcheck patch is one commit against BCR `main` at `36f5759` (2026-11-28); `git am` it onto a
clone of the registry. It was checked there by BCR's own tools: `tools/bcr_validation.py`, whose
two flags the description explains, and the presubmit itself, set up by
`bazel run //tools:setup_presubmit_repos -- --module cppcheck@2.20.0.bcr.1` and run on Linux on
Bazel 7, 8 and 9. Before filing:

- **The commit email.** `~/.gitconfig`'s `user.email` is a name, not an address, so the commit's
  author email is too. BCR requires Google's CLA, which is checked against that email; re-author
  the commit (`git commit --amend --reset-author` once the address is set) with an address the
  CLA covers.
- **`@bazel-io skip_check unstable_url`**, commented on the PR once it is open: cppcheck
  publishes no source asset, so its URL is GitHub's generated archive, as 2.20.0's was.

The rules_lint patches are commits against its `main` at `3a8af71` (2026-11-28), which has moved on
from the 2.9.1 this build carries a patch to: the clang-tidy flag filter is now
`lint/private/clang_tidy_flags.bzl`, with unit tests, and the module is renamed `rules_lint`
([rules_lint#1047](https://github.com/bazel-contrib/rules_lint/pull/1047), not yet released). So the
upstream change is not the carried one. It drops the analyzer's whole option family by prefix, where
the carried patch drops `-fanalyzer` alone, which is all this build passes; clang 22 rejects every
one of them. It was checked by its unit test, which fails without it, and end to end in a scratch
module on the host's GCC toolchain with `--copt=-fanalyzer`: before, the clang-tidy command line
carries the flag and the lint fails with `unknown argument '-fanalyzer'`; after, neither.

The cppcheck one is written on top of
[rules_lint#1120](https://github.com/bazel-contrib/rules_lint/pull/1120) (open and approved on
2026-11-29), which rewrites the same lines into deferred `Args` and adds the analysis test it
extends; its patch applies to #1120's head (`1a04a61`) and to `main` with #1120 on it. #1120's
branch is on its author's fork, so a PR cannot be stacked on it: this one is filed once #1120 has
merged. Writing it found a second loss the carried patch shares: the aspect merges the target's
compilation context with its `implementation_deps`' -- always, for a `cc_library` -- and the merged
context has no `local_defines` (checked on Bazel 7, 8 and 9). The upstream change takes them before
the merge. Checked by #1120's analysis test, extended, and end to end with the fixed cppcheck on a
source whose bug exists only as built (`BUF_LEN=4` overriding a header default of 8): before,
cppcheck reports nothing for a target with the define in `defines` or in `local_defines`; after,
both.

## The fixes the board's UBSan image found

Phase 7's UBSan image ([`docs/static_analysis_plan.md`](../../docs/static_analysis_plan.md)) trapped
twice in vendored code before it got as far as first-party code. Both fixes are carried as patches,
each with a README, and both belong upstream. Each is one commit on a branch, in a working clone, off
the pin. The commit message is written to serve as the PR description, as the flexPTP ones are.
Nothing is pushed.

| | Upstream | Branch | Carried as | Status (2026-11-30) |
|---|---|---|---|---|
| NetX Duo: `nx_link_ethernet_header_parse()` shifts a promoted `UCHAR` into the sign bit | [eclipse-threadx/netxduo](https://github.com/eclipse-threadx/netxduo) | `fix/nx-link-header-parse-shifts` (`b78ad26f`) in `~/git/netxduo-fixes`, off `c690f59` | [`patches/netxduo`](../../patches/netxduo/README.md) | **held**, not filed |
| ST's CMSIS-RTOS2 wrapper: message queues copy whole words, past the end of a shorter message | [STMicroelectronics/stm32-mw-cmsis-rtos-tx](https://github.com/STMicroelectronics/stm32-mw-cmsis-rtos-tx) | `fix/message-queue-exact-size` (`7e91a94`) in `~/git/cmsis-rtos-tx-fixes`, off `3b0b28a` | [`patches/cmsis_rtos_threadx`](../../patches/cmsis_rtos_threadx/README.md) | **held**, not filed |

Before filing either:

- **The commit email**, as for BCR above: both projects check it against an agreement. NetX Duo's
  pull requests run the Eclipse ECA check, which needs the author's address to be that of an
  Eclipse Foundation account that has signed the ECA. ST's need a CLA signed at
  [cla.st.com](https://cla.st.com).
- **NetX Duo: check `master`** for a fix since the pin; the pin is `v6.5.2.202603b_rel`.
- **ST: an issue first.** Its `CONTRIBUTING.md` asks for one before a pull request, to confirm the
  change is in scope. The fix is also a design choice ST may prefer to make differently: a table of
  the real sizes of queues whose message is not a whole number of words, and a bounce buffer. The
  issue should describe the defect on its own, with the patch offered as one way to fix it.
