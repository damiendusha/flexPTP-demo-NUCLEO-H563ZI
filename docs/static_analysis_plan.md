# Static analysis and sanitizers — a coverage plan

**Status: decided 2026-11-28. Phases 1–7 and 9 done and merged. Phase 8 done 2026-12-01,
awaiting review before it merges.** §1 lists what was in place before phase 1. The measurements in §2 are from a spike run that day on `74c2702`; they were
not committed. The maintainer's decisions are in [§5](#5-decisions-taken) and are folded into the
phases.

What this covers: cppcheck, clang-tidy, the sanitizers (ASan, LSan, UBSan, MSan, TSan), GCC's
`-fanalyzer`, and the target-side equivalents — the checks that run on the board's own code
generation, which is the one place none of the host tools reach.

## Contents

- [The recommendation](#the-recommendation)
- [1. What is already in place](#1-what-is-already-in-place)
- [2. What a spike measured](#2-what-a-spike-measured)
- [3. The phases](#3-the-phases)
  - [Phase 1 — ASan, LSan and UBSan on the host suite, gated](#phase-1--asan-lsan-and-ubsan-on-the-host-suite-gated)
  - [Phase 2 — `-fanalyzer` on the code that only exists cross-compiled](#phase-2---fanalyzer-on-the-code-that-only-exists-cross-compiled)
  - [Phase 3 — compiler warnings: where they apply, where they are silenced, what more they could say](#phase-3--compiler-warnings-where-they-apply-where-they-are-silenced-what-more-they-could-say)
  - [Phase 4 — clang-tidy, as a Bazel aspect](#phase-4--clang-tidy-as-a-bazel-aspect)
  - [Phase 5 — cppcheck, as a Bazel aspect, with the real headers](#phase-5--cppcheck-as-a-bazel-aspect-with-the-real-headers)
  - [Phase 6 — MSan, with our own instrumented libc++](#phase-6--msan-with-our-own-instrumented-libc)
  - [Phase 7 — on the board: UBSan in trap mode, and stack bounds](#phase-7--on-the-board-ubsan-in-trap-mode-and-stack-bounds)
  - [Phase 8 — fuzzing the parsers (optional)](#phase-8--fuzzing-the-parsers-optional)
  - [Phase 9 — the ARM compiler: `15.3.rel1` to `15.3.rel2`](#phase-9--the-arm-compiler-153rel1-to-153rel2)
- [4. Not planned, and why](#4-not-planned-and-why)
- [5. Decisions taken](#5-decisions-taken)
- [6. What stays uncovered](#6-what-stays-uncovered)

---

## The recommendation

Do them in this order. The first is cheap, already proven to work on this suite, and has three
findings waiting for it.

| # | What | Effort | Gate? | Why this position |
|---|---|---|---|---|
| 1 | ASan + LSan + UBSan over `bazel test //...` | S | **yes** | Works today through features `rules_cc` already ships; 17 of 17 C/C++ test targets pass their assertions under it; **three real UB sites found** (§2) |
| 2 | `-fanalyzer` on the ARM build of first-party code | S | **yes** (see the phase) | 18 first-party files are only ever compiled for the board — both network drivers, the NetX Duo NSD, both `main.c` and `cmds.c`, the console, the runtime — and have never been through it. GI-03 assumed they could not be; the pinned ARM GCC runs it |
| 3 | Compiler warnings: close the holes, measure more flags, look under vendored `-w` | M | yes, as each flag is adopted | They have already cost real defects here: U9 is a comparison `-Wextra` calls always false, hidden by flexPTP's `-w`; the port and NSD were outside `-Werror` for the same reason |
| 4 | clang-tidy, curated, as a `rules_lint` aspect; clang-tidy from `toolchains_llvm` | M | yes, on a curated list | A second path-sensitive engine (the Clang Static Analyzer) plus the `bugprone-`/`cert-` families; the editor already runs it, CI does not |
| 5 | cppcheck as a `rules_lint` aspect, from BCR's `cppcheck` with a carried patch | M | yes (as now) | Pinned at last, sees the HAL and the kernels' headers it never has, and deletes two workarounds |
| 6 | MSan over the whole suite: `toolchains_llvm`, our own instrumented libc++ | L | yes, once clean | Uninitialised reads are the one class no current tool checks at run time |
| 7 | UBSan in trap mode on the `dbg` firmware; static stack bounds | M | HIL | The only items here that check the code the board actually runs |
| 8 | Fuzz the PTP and Ethernet parsers | M | no | Optional. Network-facing parsers are where the sanitizers pay most |

TSan is not planned; see [§4](#4-not-planned-and-why).

---

## 1. What is already in place

| Check | Covers | Gates | Where |
|---|---|---|---|
| `-Wall -Wextra -Werror` (D13) | first-party code, **ARM build only**, `dbg` and `opt` | Build job | `first_party_warnings` in `toolchain/BUILD.bazel` |
| `-Wall` | host builds, tests included — **no `-Wextra`**, which CMake had on every test, and no `-Werror` | no | `rules_cc`'s autoconfigured host toolchain (measured with `aquery`) |
| GCC `-fanalyzer` | first-party code compiled for the **host**: the NSD units, framer, link state, `mac_drv.c` via `host_mac_drv`, the Ethernet model, the FIFO, the CLI | warnings only | `HOST_ANALYZER`, [`lib/BUILD.bazel`](../projects/flexptp_demo_stm32h563/lib/BUILD.bazel) |
| cppcheck 2.19 (`warning,portability`) | both projects' directories and `lib/`, with CMSIS headers but **no HAL or kernel headers** | Static analysis job | [`ci.yml`](../.github/workflows/ci.yml) |
| clang-tidy | whatever file is open, in the editor, with clang-tidy's defaults — there is no `.clang-tidy` | no | `--clang-tidy` in `.vscode/settings.json` |
| Guard-page heap | use-after-free in flexPTP's teardown, on the FreeRTOS POSIX port | Tests job | `patches/flexptp/test/efence_heap.c` |
| C++ rules | no `operator new`/`delete`, `__cxa_throw` or RTTI in either linked image | Tests job | `//tools/ci:cxx_rules_test` |
| Mutation testing | that the tests can fail | by hand | [testing_architecture.md](../projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo/docs/testing_architecture.md#mutation-testing-is-the-entry-fee) |
| RTOS run-time checks | ThreadX stack checking (`dbg` only), FreeRTOS `configCHECK_FOR_STACK_OVERFLOW 2`, NetX Duo packet debug info, the bounded `_sbrk` | on the board | `tx_user.h`, `FreeRTOSConfig.h`, `nx_user.h`, `runtime/sysmem.c` |
| Malformed PTP | the board's receive path against bad packets | HIL | `tools/hil/ptp_fuzz.py` |

What the docs say about the rest:

- **Sanitizers were deferred, deliberately.** [bazel_migration.md §1.1](bazel_migration.md#11-from-bcr-rule-sets-only)
  lists `toolchains_llvm` as not taken because "the sanitizer configs are not part of this
  migration". Nothing has picked them up since. `test_cli.cpp` notes that a one-byte overrun it
  pins "under ASan or Valgrind … would be caught; here the assertion is that nothing is lost".
- **GI-03** ([review_v1_opus_5p0.md](../projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo/docs/review_v1_opus_5p0.md#gi-03--add-static-analysis-to-ci))
  asked for cppcheck *or* clang-tidy and noted the compile database. cppcheck and `-fanalyzer`
  were done; clang-tidy never was.
- **The guard-page heap is a hand-built ASan** for one defect class, written because heap_4
  hides a use-after-free by returning the block to its free list. It coexists with ASan (§2).

---

## 2. What a spike measured

`bazel test --features=asan --features=ubsan //...`, 2026-11-28. Results:

- **The firmware is untouched.** A `rules_cc` feature only takes effect in a toolchain that
  declares it. The host toolchain declares `asan`, `lsan`, `tsan` and `ubsan`; the ARM toolchain
  declares none of them. Both firmwares built and both C++-rules tests passed in the same
  invocation, so even a plain `bazel test --config=asan //...` cannot break them.
- **Everything ran.** That includes the parts most likely to break: the MAC driver tests with the
  `MAP_32BIT` arena and `-no-pie`, real ThreadX on pthreads, the FreeRTOS POSIX port, and the
  guard-page heap. Pass 1 (fatal UBSan, leak checking on) went 20/25, with the 5 failures listed
  below. Pass 2 (UBSan reporting and continuing, leak checking off) went **17/17 C/C++ test
  targets passing their own assertions, with zero ASan memory errors.**
- **Cost.** About 22 s to rebuild every C/C++ test and its dependencies with the sanitizers.
  Over `//...` it was 134 s, because the features also reach the *target-configuration* OpenOCD
  that `//tools/flash:openocd_capability_test` checks: it was rebuilt with ASan (and passed). The
  exec-configuration copy that `:flash` runs is not touched — `--features` does not reach the exec
  configuration.

The five failures, all explained:

| Test | Report | Whose | Verdict |
|---|---|---|---|
| `//projects/…/lib:sysmem_bounds_test` | `sysmem_bounds.h:65` negation of `INT64_MIN` | **ours** | **Real UB, on the host only.** `(uintptr_t)(-(intmax_t)incr)` negates in a *signed* type; on the target `intmax_t` is wider than `ptrdiff_t`, so it is safe there, but on x86-64 both are 64 bits. The test that fails is `TheMostNegativeIncrementDoesNotOverflowOnNegation`, which passed by two's-complement luck. The comment above the line already says "negate in an unsigned type": `0u - (uintptr_t)incr` |
| `//patches/flexptp/test:notification_test` | `msg_utils.c:214` left shift of 968000000 by 8 overflows `int` | flexPTP | **Real UB, on both targets.** `FLEXPTP_htonl` shifts its argument in the argument's own type; applied to `TimestampI.nanosec`, an `int32_t`, `<< 8` overflows for any value of 2²³ ns or more. A `uint32_t` cast inside the macro fixes it. A carried patch and an upstream issue, by the process in [patches/flexptp/README.md](../patches/flexptp/README.md) |
| `//patches/flexptp/test:rx_validation_test` | `msg_utils.c:246`, the same macro via `FLEXPTP_ntohl` | flexPTP | the same defect. A third site, the seconds shift at `:245` (an `int64_t`, overflowing whenever the last wire byte is `0x80` or more), was hidden behind it — UBSan stops at its first report — until U15's own test reached it. U15 fixes all three |
| `//patches/flexptp/test:teardown_test` | LSan: 104 B from `event_create` in `pxPortInitialiseStack`, 1 B from `prvMarkAsFreeRTOSThread` | FreeRTOS POSIX port | Per-thread bookkeeping still live at exit, one object each. Suppress |
| `//projects/…/flexptp_freertos_lwip_demo/test:test_rtos_context` | LSan: 1 B from `prvMarkAsFreeRTOSThread` | FreeRTOS POSIX port | the same; suppress |

---

## 3. The phases

Each phase has an acceptance check that includes a **non-vacuity probe**: a deliberate defect
that must turn it red. That is the same rule the cppcheck and `-fanalyzer` work followed, and for
the same reason — a check whose first clean run was the tool failing to start has happened here
before (GI-03).

### Phase 1 — ASan, LSan and UBSan on the host suite, gated

**What.** A `--config=asan` in `.bazelrc`, using the features rather than `--copt`:

```
# Host sanitizers. Features, not --copt: a feature only takes effect in a toolchain that declares
# it, the ARM toolchain declares none of these, and so the firmware is untouched.
build:asan --features=asan --features=ubsan
test:asan --test_env=ASAN_OPTIONS=detect_leaks=1:detect_stack_use_after_return=1:strict_string_checks=1
```

`rules_cc`'s sanitizer features already add `-fno-sanitize-recover=all` and
`-fno-omit-frame-pointer`, so UBSan is fatal without any environment variable.

**Then:**

1. **Fix `sysmem_bounds.h:64`** as its own comment says. Target codegen is unaffected, because
   there `intmax_t` is already wider than `ptrdiff_t`.
2. **Carry the flexPTP fix as `0015-u15`**, with a host test that round-trips a nanosecond value
   of 2²³ or more. Prepare its upstream branch and pull request the way #37–#40 were, **for the
   maintainer's review before anything is pushed or opened**.
3. **Suppress the two FreeRTOS POSIX-port leaks in code, not in the environment.** A
   `__lsan_default_suppressions()` in the FreeRTOS host-support library, naming exactly
   `prvMarkAsFreeRTOSThread` and `event_create`, with the reasoning beside it. That way the
   suppression travels with the library that needs it and cannot be lost from a command line.
4. **A CI job** over the C/C++ tests:
   `bazel test --config=asan $(bazel query 'kind(cc_test, //...)')`. Not `//...`: that would also
   rebuild an ASan OpenOCD for the capability test, for nothing. Keep the job separate from
   `Tests`, so that a sanitizer finding and a functional failure read as different things.

**Phase 1b — make ASan see inside the arena.** The driver's descriptors and buffers come from
`host/host_arena.c`, which `mmap`s with `MAP_32BIT` and is invisible to ASan: no redzones, so a
DMA overrun inside the arena is not caught. That is the memory the driver tests exist for. Under
`__SANITIZE_ADDRESS__`, give each arena allocation a poisoned gap with
`ASAN_POISON_MEMORY_REGION`. The same applies, less urgently, to any custom pool a host test
exercises.

*Done, 2026-11-28, and measured before and after.* The arena poisons all it has not handed out,
with a 64-byte gap in front of each allocation, and the model gives the TX ring an allocation of
its own (only the state block and the RX ring must be adjacent). The probe: the driver's RX-ring
loop changed from `<` to `<=`, writing one descriptor past the ring. Before, every driver test
passed it, under ASan too — the write landed on the first TX descriptor, which the driver clears
a few lines later. After, all three report `use-after-poison`, a 4-byte write in
`ETHHW_InitPeripheral`. What it cannot reach: the frame buffers stay back to back, because the
driver strides through one block, so a frame overrunning into the next buffer is still invisible.

**Acceptance.** The CI job is green. These probes each turn it red: a heap overflow in a unit
test; the driver writing past the end of a descriptor ring (this one needs 1b); a signed
overflow in a first-party unit; and a leaked allocation in a first-party test. The firmware
build IDs are unchanged. *All met on 2026-11-28; see the phase's commits.*

**Risk.** `-fsanitize=address` uses the host's shadow memory below 2 GB, the same region
`MAP_32BIT` draws from. It worked in the spike; an arena large enough to collide would fail at
startup, not silently.

### Phase 2 — `-fanalyzer` on the code that only exists cross-compiled

**What.** The pinned `arm-none-eabi-gcc` 15.3 runs `-fanalyzer` (verified). Today it runs only on
the host build, so the 18 first-party files that are never compiled for the host have never
been analysed (measured with `aquery`, both firmwares against every host test):

- ThreadX firmware: `main.c`, `cmds.c`, `eth/eth_drv_netxduo.c`, `eth/ethernet_netxduo.c`,
  `ptp/nsd_netxduo.c`, `ptp/ptp_tx_timestamp.c`
- FreeRTOS firmware: `main.c`, `cmds.c`, `eth/eth_drv_lwip.c`, `eth/ethernet_lwip.c`
- `lib/`: `io/serial_io.c`, `io/standard_output.c`, `ptp/ptp_port_stm32h563.c`, and the runtime —
  `sysmem.c`, `syscall.c`, `build_id.c`, `system_stm32h5xx.c`, `cpp_support.cpp`

(`mac_drv.c`, `phy_common.c` and `cli.c` look cross-only but are not: the host compiles them
through their `_uut.c` wrappers.)

**How.** Two toolchain features on the ARM `cc_toolchain`. A command-line switch, `analyze`,
does nothing on its own. A `first_party_analysis` feature added to the `FIRST_PARTY` lists
`requires` that switch, so it is inert unless asked for, and when asked for it reaches only
first-party targets, never NetX Duo, ThreadX or the HAL. It adds `-fanalyzer -Wno-error`:
`-Wno-error` is acceptable because this is a separate advisory job, and the normal build job
still enforces D13.

**Acceptance.** `bazel build --config=opt --features=analyze` over both firmwares, with the
findings triaged. A NULL dereference added to `cmds.c` is reported.

**Cost.** `-fanalyzer` is slow, but only first-party files pay it.

*Done, 2026-11-28 — with three changes from the above, each for a reason found on the way.*

1. **The first finding was the plan's own premise.** `flexptp_library()` compiled the port and the
   NetX Duo NSD *into* flexPTP's library, `-w` and all, and `-w` silences every warning wherever
   it sits on the command line. So `ptp_port_stm32h563.c` and `nsd_netxduo.c` had been outside
   the `-Werror` gate (D13) all along — an unused variable in `nsd_netxduo.c` built — and
   `-fanalyzer` would have been silent on them too. The macro now builds them as a first-party
   library of their own. Every object compiles byte-identically either way (`opt`; in `dbg` only
   the object path recorded in the debug info differs), and nothing new warned.
2. **A gate, not advisory.** The ARM compiler is pinned by sha256, so a new analyzer diagnostic
   arrives only with a toolchain bump — D13's argument for `-Werror`, which applies here as it
   does not to the host's distro GCC. And an advisory run cannot work under Bazel: a cached
   compile prints nothing, so a finding would show in one CI run and vanish from every later
   one. It runs as the last step of each Build job, both firmwares × `dbg` and `opt`; the two
   optimisation levels find different things (only `-O0` reported the halt loops, only `-O2` the
   command-table copy), so both are needed.
3. **Triage.** 17 reports in all. 15 were `-Wanalyzer-infinite-loop` on the deliberate halts that
   end every fatal path — fault handlers, the stack-overflow and malloc hooks, asserts, `_exit`,
   `_sbrk`'s exhaustion halt — so that check is off for this build, with the list beside it. Two
   were `-Wanalyzer-overlapping-buffers` in `cli.c`: false positives, but one rested on an
   invariant held by another function, so both copies were rewritten rather than suppressed —
   and the compaction of the command table turned out to have no test at all (deleting the copy
   outright passed the whole suite). It has one now, and the history four.

Probes: a NULL dereference added to `cmds.c` or `nsd_netxduo.c` fails the analysis and not the
plain build. A lookup that can return NULL, dereferenced unchecked, is caught at both levels; a
dereference inside `if (p == NULL)` is caught at `-O2` only.

### Phase 3 — compiler warnings: where they apply, where they are silenced, what more they could say

**Why.** Warnings have already cost this project real defects, each time by their absence:

- **U9** (#34): flexPTP compares a short enum with `-1`, which the arm-none-eabi ABI makes always
  false, so GCC deletes the shutdown branch. `-Wextra`'s `-Wtype-limits` says exactly that —
  "comparison is always false due to limited range of data type", checked with the pinned
  compiler; `-Wall` alone does not — but flexPTP compiles with `-w`.
- **The port and the NetX Duo NSD** were outside the `-Werror` gate because they were compiled
  into flexPTP's library, under its `-w` (found in Phase 2, fixed in `4dfffe0`).
- **The host tests** compile with `-Wall` only. The CMake suite had `-Wall -Wextra`; the migration
  lost it, the same way it lost `-fanalyzer`.
- **The `dbg` image was built at `-O0`** (until item 6 below), where the flow-dependent warnings — `-Wmaybe-uninitialized`,
  `-Wnull-dereference`, `-Warray-bounds`, `-Wstringop-*` — mostly do not run. Only the `opt` build
  sees them, and Phase 2 measured the same kind of difference for the analyzer.

**What.**

1. **Audit where warnings apply, and make it a check.** From `bazel aquery`, every compile of
   both firmwares (`dbg`, `opt`) and of the host tests, classified by origin and flags. A
   first-party compile without `-Werror` on the board, or without `-Wextra` on the host, is a
   hole; so is a vendored one without `-w`. A script over that output in CI fails on a hole.
   Probe: put `-w` back on the port's compile — it must go red.

   *Done, 2026-11-28:* `tools/ci/check_warning_scope.py`, in the Tests job, with unit tests of its
   classification (`//tools/ci:warning_scope_test`). Its first run found two more holes of the
   `flexptp_library` kind, both host-side: the patch tests' fakes (`fake_port.c` in three libraries,
   `efence_heap.c`) and the FreeRTOS test's shims (`host_support.c`, `cmsis_host_device.c`), each
   compiled inside a library that put `-w` on vendored code beside it. Each is now a first-party
   library of its own, and none warned once exposed. Vendored, besides `external/` and
   `third_party/`: lwIP contrib's `sys_arch.c`, compiled `-w` on purpose. A vendored compile
   without `-w` is not treated as a hole after all: without the first-party features it has no
   `-Werror`, so it can only make noise. Probes: `-w` on the port and NSD, and on a host fake —
   both red, naming the files.
2. **Measure more flags on first-party code**, each one counted on both firmwares in both
   configurations, then adopted (clean, or worth the fixes) or rejected with its numbers:
   `-Wcast-align=strict` (F62 was an access the silicon rejects), `-Wdouble-promotion` (the FPU
   is single-precision, so an accidental `double` is a software-emulated call), `-Wundef` (an
   `#if` on a misspelt configuration macro is silently 0), `-Wshadow`, `-Wformat=2`,
   `-Wformat-truncation=2` and `-Wformat-overflow=2` (the console is printf-shaped),
   `-Wstrict-prototypes` and `-Wmissing-prototypes`, `-Wnull-dereference`, `-Wduplicated-cond`,
   `-Wduplicated-branches`, `-Wlogical-op`, `-Wvla`, and `-Wconversion`/`-Wsign-conversion`
   (expected to be noisy on register code; measure before deciding, and consider them per
   library rather than everywhere). `-Wstack-usage=` belongs with Phase 7's stack bounds.

   *First result, 2026-11-28: the console was never format-checked at all.* `-Wformat=2` was
   silent because `MSG()` had no `format(printf)` attribute, so no format reaching it was ever
   compared with its arguments. Declared printf-like, it found nine calls on the target passing a
   `uint32_t` -- an `unsigned long` there -- to an `int` conversion (twelve conversions), and one
   on the host passing a `size_t` to a `*` width. All harmless where `int` and `long` are both
   32 bits; the reason the attribute could not just be added was the defect underneath. embfmt
   read `l` as 64 bits, so GCC's own fix-it, `%lu`, would have taken two words for one -- the
   `C++867591983928594` `osinfo` once printed, worked around with a cast. Now
   `patches/embfmt/0002` makes `l` read a `long` and `ll` a `long long`; the calls use
   `PRIu32`/`PRIX32`, right on both platforms; `osinfo` prints `%lu` uncast; and the HIL check
   `cpp_ctor` asserts the number, which only the target can prove (it also stopped taking the
   first word of `DID NOT RUN` as a pass). The same firmware built without `0002`, on the board:
   `cpp_ctor` FAIL on `C++6556890167213495570`, and the PHY address printed as `@212416197558279`
   -- `PRIu32` is `"lu"` under newlib, so the new calls depend on the patch. One of the ten hid a
   real defect: `cli.c`'s `hist` padding was computed unsigned, whatever its cast
   said, and with no commands registered wrapped to a width of 4 294 967 295. Probe:
   `MSG("%u", (uint64_t)1)` fails the build. What the attribute cannot see is a conversion
   embfmt lacks but C has -- the `-` flag above all, which faulted the board once -- listed in
   `standard_output.h`.

   Two lessons for the measurement itself. The first tally was seven calls, not nine: a warning
   whose location is a macro (`ANSI_COLOR_*`) is reported in `term_colors.h`, reached through
   `bazel-out/.../_virtual_includes/`, which the script took for a vendored header -- so first-party
   headers seen through an `include_prefix` must count as ours, and the per-flag numbers are
   re-taken that way before anything is adopted or rejected. And the host sees what the target
   cannot (a 64-bit `size_t`), so format warnings are read on both. Separately, `--config=asan`
   now runs without `-fanalyzer`: under UBSan it reported UBSan's own NULL tests on `memset`'s and
   `strlen`'s arguments as `-Wanalyzer-deref-before-check`, and the plain host build already
   analyses the same code.

   *Measured, 2026-11-28,* with the format check in place and first-party headers counted as
   ours: each flag on every first-party compile of both firmwares, `dbg` and `opt`, warnings
   only. "Ours" is distinct sites; "vendored" is vendored headers reached from our compiles,
   which a first-party `-Werror` would fail on just the same.

   | Flag | Ours, dbg / opt | Vendored | Where | Outcome |
   |---|---|---|---|---|
   | `-Wdouble-promotion` `-Wshadow` `-Wformat=2` `-Wformat-overflow=2` `-Wformat-truncation=2` `-Wnull-dereference` `-Wduplicated-cond` `-Wlogical-op` `-Wvla` `-Walloca` `-Wpointer-arith` | 0 / 0 | 0 | | **adopted**, each probed: a snippet written to trigger it fails the build naming it -- as do the seven adopted below, in `dbg` and `opt`. `-Wnull-dereference` fails only in `opt`; the path isolation it rides on does not run at `-Og` |
   | `-Wstrict-prototypes` `-Wold-style-definition` | 0 / 0 | 0 | | **not adopted**: C compiles as GCC 15's default `gnu23`, where `int f()` is already a prototype (`f(1)` is an error) and an old-style definition already warns. Nothing pins `-std=` for C; a compiler bump that changed the default would want to |
   | `-Wformat-signedness` | 1 / 1 (3 conversions) | 0 | ThreadX `cmds.c:57`: kernel version macros, `int`, to `%u` | **adopted**, `%d`. Its diagnostic is filed under `-Wformat=`, not its own name |
   | `-Wundef` | 1 / 1 | 2 | lwIP port `sys_arch.h:55` (`LWIP_COMPAT_MUTEX`); the HAL's hash header (`USE_HAL_HASH_SUSPEND_RESUME`), which our `hal_conf.h` does not define | **adopted**: both defined to 0 in our configuration headers -- lwIP's own default, which the contrib port tests before `sys.h` supplies it, and ST's off |
   | `-Wcast-align=strict` | 2 / 2 | 0 | `mac_drv.c` | **adopted**: the init struct's rings are `ETHHW_DescFull *`, not `uint8_t *` that both callers cast to and the driver cast back |
   | `-Wduplicated-branches` | 2 / 0 | 0 | `eth_drv_lwip.c`, `dbg` only | **adopted**: lwIP's template MIB2 counting, whose arms are both empty with MIB2 off, is under `#if MIB2_STATS` as lwIP's own drivers have it |
   | `-Wsign-conversion` | 4 / 4 | 0 | `phy_common.c` 2, `cli.c`, the port | **adopted**: the PHY sweep returns the `uint32_t` it stores; the CLI's `int8_t` index is cast, behind a `_Static_assert` that 64 commands fit |
   | `-Wfloat-conversion` | 2 / 2 | 0 | the port, `ptp_port_stm32h563.c` | **adopted**, and the one with a cost behind it: `ptp pps` computed the nearest power of two with `round()` and `exp2()` on doubles, which on a single-precision FPU are library calls -- 4.5 KB of each image's text. Now `roundf(log2f())`, clamped as a float, and a shift. `ptp pps` reports what it did before for every input tried on the board |
   | `-Wswitch-enum` | 2 / 2 | 0 | both `main.c` | **rejected**: it asks a switch with a `default` to list every enumerator anyway, and both hits are the PTP event callback, which handles one of flexPTP's 23 user events (`PTP_UEV_INIT_DONE`) on purpose. `-Wall`'s `-Wswitch` already catches a switch with no `default` that misses one |
   | `-Wcast-qual` | 1 / 1 | 0 | `nsd_netxduo.c` | **adopted**: NetX Duo keeps a socket's name as `CHAR *`, so the names are writable statics rather than literals with `const` cast away |
   | `-Wconversion` | 24 / 24 | 0 | `mac_drv.c` 9, `cli.c` 8, `phy_common.c` 3, … | **rejected**, decided 2026-11-29: every site is a narrowing that is safe by construction -- `strlen()` of a help line of at most 192 bytes into a `uint8_t`, ring indices and register fields into `uint16_t`, a frame length bounded by its buffer. Adopting it is 24 casts that restate what the code guarantees, and one more on every register or length expression after; its two subsets with defects behind them, `-Wsign-conversion` and `-Wfloat-conversion`, are adopted above |
   | `-Wmissing-prototypes` | 69 / 69 | 0 | both `main.c` 18, `syscall.c` 18, `cmds.c` 10, … | **adopted**, decided 2026-11-29, C only. File-local functions are `static`, which found two dead ones (`btn_cb()` in both `main.c`, the port's `ptphw_restart_pps()`), deleted. Cross-file ones are in the headers their callers include, replacing three hand-written `extern`s: `flexptp_uev_count()` in both `cmds.c`, `ethernetif_init()`, and the TX-ring test's `ETHHW_ProcessTx()`, now in a private `mac_drv_internal.h`. The driver's and the console's `__weak` hooks are in `mac_drv.h` and `serial_io.h`, so every override is checked against its call. newlib's syscall hooks are declared as newlib declares them, in `runtime/syscalls.h` -- newlib does only under `_LIBC` -- and ST's definitions, which had drifted (`char *` for `const char *`, `int` for `size_t` and `clock_t`), now match. What only assembly calls, the IRQ handlers and the fault reporter, is declared beside its definition, since no header can check a caller in assembly. Probed in `dbg` and `opt` |
   | `-Wredundant-decls` | 2 / 2 | 140 | `sysmem.c`; NetX Duo's `nx_ip.h`, `nx_udp.h`, `nx_ipv4.h`, ThreadX's `tx_port.h` | **rejected**: the vendored headers reach us through `-I`, not `-isystem`, so they would fail first-party compiles |
3. **Look under the vendored `-w`, once.** Compile flexPTP, NetX Duo, ThreadX, the HAL, lwIP,
   FreeRTOS and embfmt with `-Wall -Wextra`, without `-Werror`, and triage what appears. flexPTP
   first, since U9 is exactly this kind of finding and the upstream route exists. A report, not
   a gate: the warnings are not this project's to fix, but the defects behind them might be.

   *Done, 2026-11-28:* `tools/ci/vendored_warnings.py`, kept for the next pin or compiler move
   (its command rewriting is tested, `//tools/ci:vendored_warnings_test`). It re-runs every
   vendored compile of both firmwares from `aquery` without `-w`, compiling to `/dev/null` so the
   optimiser's warnings run too: 922 compiles, 31 distinct warnings in `opt`, the same in `dbg`.

   - **NetX Duo, ThreadX, the HAL, lwIP and FreeRTOS: none.** Not one warning under `-Wall
     -Wextra` in their 882 compiles. F63's `-Wstringop-overflow` in lwIP's DHCP does not appear at
     today's pins.
   - **flexPTP, 25.** Nineteen are `-Wformat`, now that `MSG()` is checked, and every one is a
     `long` passed to an `int` conversion of the same 32 bits -- the type's name, not its width,
     so nothing misprints; one more is a space flag on `%u`, which embfmt honours and C ignores.
     Four `-Wmissing-braces` are style, an unused `mtx_print()` is a debugging aid, and the one
     `-Wimplicit-fallthrough` (`slave.c:168`, idle into skew correction) is intended.
   - **One real flexPTP defect**, which appeared under *our* name because it reaches `embfmt()`
     through our `FLEXPTP_SNPRINTF` macro: `tsPrint()` (`timeutils.c`, behind the `time` command) leaves
     `month` unset when its year split, which tests `rem > T_SEC_PER_YEAR` where `>=` is meant,
     leaves a day 366 or 367. Reproduced on the host: the first second of three years in four
     prints the previous year, that day, and a month off the stack -- 2025-01-01 00:00:00 is
     `367-01-2024 00:00:0`, 1971-01-01 is `366-04-1970`, and the 20-byte buffer cuts the seconds.
     Carried as U17, decided 2026-11-29: `patches/flexptp/0017`, host test `date_print_test`,
     filed upstream on 2026-11-29 as [#43](https://github.com/epagris/flexPTP/pull/43).
   - **One defect of ours**, in the same blind spot: `flexptp_options.h`'s `PTP_SET_CLOCK` passed
     the seconds through `labs()`, copied from flexPTP's example ports. `labs()` takes a 32-bit
     `long`, so from 2038 the `(uint32_t)` seconds flexPTP passes would have been read as negative
     and mirrored. Fixed. The structural point is the larger one: the options headers are
     first-party code that only vendored compiles ever include, so no first-party gate sees
     them -- this survey is the only thing that does.
   - **embfmt, 2:** an unused variable, and a signed/unsigned loop bound that cannot be negative.
     **ST's CMSIS-RTOS wrapper for ThreadX, 2:** thread and timer entries cast from
     `void (*)(void *)` to `void (*)(ULONG)`, a call through an incompatible type -- undefined in C,
     identical on this ABI, where both are one 32-bit register.
4. **The host.** Restore `-Wextra` on first-party host code, as warnings. *Done, 2026-11-28:* a
   `--per_file_copt` in `.bazelrc` matched on first-party paths, with `-Wno-unused-parameter` as
   on the board; all 40 first-party host compiles took it and none warned. The audit now requires
   it, and without the line 37 host compiles fail it. Whether the host can
   gate is a separate decision: its compiler is the distro's and floats, which is the reason it
   does not today — Phase 4's pinned LLVM would remove that reason, if the host builds moved
   onto it.
5. **The linker and the assembler.** A link warning today is printed and ignored. Audit what the
   links say (`--print-memory-usage` aside), and consider `-Wl,--fatal-warnings`; likewise the
   startup assembly.

   *Done, 2026-11-28.* What they said: nothing. In every firmware link of this phase's 43 build
   logs, `dbg`, `opt` and fastbuild, the linker printed its memory table and no warning, and the
   assembler none either. So both are fatal now, at no cost: `-Wl,--fatal-warnings` on the
   firmware link, and `-Wa,--fatal-warnings` on first-party assembly through `first_party_warnings`.
   The two startup files, `startup_stm32h563zitx.s` and ThreadX's `tx_initialize_low_level.S`,
   had not requested the first-party features at all; they do now, and since they are
   preprocessed they take the C flags for their `#if` lines too, clean. The warning audit checks
   first-party assembly instead of skipping it. Probes: a `.warning` directive in the startup
   file, and a symbol with a `.gnu.warning` section referenced from another object, each fail
   the build (the second builds without the flag, printing the warning, which is how every link
   warning was treated before); removing the startup target's features turns the audit red, naming
   the file. The ThreadX port's own `.S` files are vendored and see neither flag.
6. **The optimisation level of `dbg` and fastbuild**, because it decides which of the above can
   fire at all in a debug build. *Decided 2026-11-28: both are `-Og` now.* Measured with `dbg`'s
   flags, both firmwares: text −29 % / −26 % (ThreadX 221 776 → 158 616 B, FreeRTOS
   224 376 → 165 008 B), within 1.5 % of `-O2`; every level from `-O0` to `-O2` builds clean
   under `-Werror` with no new warning; first-party functions with a stack frame 250 → 87, the
   largest 552 → 520 B; and the UID — F62 — is still read with word loads. `-O1` was 1–2 %
   smaller again and worse to debug, so it was not taken. Both `dbg` images re-verified with S8,
   and the C++ rules are now asserted on every image the Build jobs make, release included.

**Acceptance.** The audit runs in CI and goes red on the probe; every adopted flag is clean on
both firmwares in both configurations and has a probe of its own; the vendored survey is
triaged, with anything real taken upstream by the U-process.

*Met, 2026-11-29.* The audit is in the Tests job and goes red on each of its probes. Nineteen flags
are adopted beyond `-Wall -Wextra`, plus `-Wa,--fatal-warnings` and `-Wl,--fatal-warnings`, each
clean on both firmwares in `dbg` and `opt` and each with a probe that fails the build; five are not
adopted, each with its numbers and reason. The survey is triaged, and its one upstream defect is
carried as U17 with its pull request drafted. What the phase found, beyond the flags themselves:
`MSG()` was never format-checked, because embfmt read `%l` as 64 bits (now `patches/embfmt/0002`);
`ptp pps` pulled 4.5 KB of double-precision libm into each image; the CLI's `hist` padding wrapped
with no commands; HIL `cpp_ctor` passed on `DID NOT RUN`; `PTP_SET_CLOCK` would have mirrored the
time from 2038; two dead functions; three hand-written `extern`s; and newlib's hooks defined against
signatures that had drifted. Every change to firmware code was re-verified with S8 on both release
images.

### Phase 4 — clang-tidy, as a Bazel aspect

**What.** clang-tidy over first-party targets, run by `aspect_rules_lint`'s clang-tidy aspect with
the clang-tidy from a `toolchains_llvm` LLVM distribution, both from BCR and pinned. The aspect
analyses each target with that target's own compile context, so there is no
`compile_commands.json` step, and results are cached per target like any other action. Its
`clang-analyzer-*` checks are the Clang Static Analyzer: a second path-sensitive engine with
different strengths from `-fanalyzer`, so it is worth having both. Separate `scan-build` runs are
therefore unnecessary. `toolchains_llvm` supplies the binary only; it is not registered as a C++
toolchain here (MSan's opt-in config in Phase 6 is the one place that does).

**Checks**, in a root `.clang-tidy`. That file also configures the editor, which already runs
clang-tidy through clangd, so the editor and CI would finally agree:

- **On:** `clang-analyzer-*`, `bugprone-*`, `cert-*` (the C rules especially: `cert-err33-c` for
  unchecked return values, `cert-int*`, `cert-str*`), `misc-*`, `portability-*`, and
  `performance-*` for the C++ units.
- **Off, as noise on register-level code:** `bugprone-easily-swappable-parameters`,
  `readability-magic-numbers`, `readability-identifier-length`, `hicpp-signed-bitwise`, and
  `cppcoreguidelines-pro-type-cstyle-cast` (most of this tree is C).
- **Gate:** `WarningsAsErrors` on a curated subset, starting with `clang-analyzer-*` and the
  `bugprone-` checks that come up clean or get fixed. Suppressions are `NOLINT(check)` with a
  reason, the same rule as cppcheck's inline suppressions.

**The known obstacle — spike it first.** The board's targets compile with `arm-none-eabi-gcc`
flags. clangd copes through `--query-driver`, which asks the compiler for its built-in include
paths; clang-tidy cannot ask. It needs `--target=arm-none-eabi`, the newlib include directories
(from `arm-none-eabi-gcc -xc -E -v -`) as `-isystem`, and the GCC-only flags dropped, the way
`refresh_compile_commands.py` already drops `-fanalyzer`. Find out how much of that the aspect's
argument handling allows before choosing between linting the ARM build and linting each
first-party file's host build where one exists.

**Acceptance.** The CI job is green on the curated set. A NULL dereference and an unchecked
`snprintf` truncation, each added to a first-party file, are both reported.

*Done, 2026-11-29 -- with two changes from the above, each for a reason found on the way.*

- **The clang-tidy is LLVM 22.1.8's, but not through `toolchains_llvm`.** It works, and it unpacks
  the whole release: 1.9 GB downloaded, 12 GB on disk, nearly all of it tools this phase does not
  run, against the 14 GB a standard GitHub runner documents. clang-tidy itself is one statically
  linked binary plus clang's builtin headers, so `//bazel:clang_tidy.bzl` unpacks those two from
  the same tarball, checked against the sha256 `toolchains_llvm` 1.13.0 pins for it: 190 MB.
  Decided 2026-11-29. `toolchains_llvm` arrives in Phase 6, where MSan needs the whole toolchain.
- **The board's build is what is linted**, which the spike found possible. `rules_lint` hands
  clang-tidy each target's own flags, less the `-W` ones; what it cannot hand over is what
  `arm-none-eabi-gcc` knows without being told. Left alone, clang analysed for the host -- the CLI's
  command struct was reported with 13 bytes of padding, its x86-64 layout, where the board has 5 --
  against the build machine's `/usr/include`. `tools/lint/linters.bzl` adds `--target=arm-none-eabi`,
  newlib as `-isystem`, libstdc++ as `-cxx-isystem`, and `-nostdlibinc -nostdinc++`, so clang uses
  nothing of the machine's and none of its own libc++. The target set is every first-party library
  the two firmwares link (`tools/lint/clang_tidy.sh`, since phase 5 `lint.sh`); the in-tree targets that compile vendored code
  -- flexPTP's half of `flexptp_library`, lwIP's `sys_arch.c`, ARM's CMSIS-RTOS wrapper -- are
  tagged `no-lint`.

Measured over those 45 sources with the plan's check list: 827 findings, nearly all of three
kinds that do not fit bare-metal code -- `misc-include-cleaner` (519) against umbrella headers,
`performance-no-int-to-ptr` (125) and `core.FixedAddressDereference` (19) on every register access,
and `insecureAPI.DeprecatedOrUnsafeBufferHandling` (55) on every `memcpy`, which wants C11 Annex K.
`.clang-tidy` turns those off with the rest that duplicate a GCC flag phase 3 already decided
(`narrowing-conversions` for `-Wconversion`, `use-internal-linkage` for `-Wmissing-prototypes`) or
that newlib and the linker script force (`reserved-identifier`), each with its reason in the file.
What remained was fixed:

- **A NULL path** in the descriptor-ring dumper (`mac_drv.c`): an `else if` left `ring` NULL for a
  ring id that was neither RX nor TX. Debug code, unused today.
- **A dead store** in `MSG()`: the formatted length, overwritten before it was read.
- **`get_param_value()`**, in `cli.h`, called by nothing here or in flexPTP, copying a token into a
  buffer whose size it never learned. Deleted.
- **`ptp pps abc`** turned the PPS output off: `atof()` reads it as 0. Now `strtod()`, and a
  frequency that does not parse is refused.
- Style the gate now holds: `strcmp()` compared with 0, a `switch` with a `default`, an enum
  initialised first-only.

Three exceptions are `NOLINT(check)` with their reason: two `strcpy()`s bounded by construction,
the NetX Duo driver's deliberately identical `switch` arms, and the NSD's comparison with flexPTP's
shutdown sentinel, the enum's own `-1` -- the form U9 taught. Probes: a NULL dereference
(`clang-analyzer-core.NullDereference`) and an unchecked `snprintf` (`cert-err33-c`), each added to
a first-party file, fail `tools/lint/clang_tidy.sh`. The CI job is **Lint (clang-tidy)**.

`aspect_rules_lint` brought two costs of its own. Its dependency `rules_buf` pins `rules_go`
0.42.0, which predates Bazel 9 and registers its toolchains globally, so with it in the graph
*every* build failed toolchain resolution, firmware included; `MODULE.bazel` overrides it to
0.65.0. And it depends on `aspect_tools_telemetry`, which POSTs usage reports to Aspect on fetch by
default; `.bazelrc` sets `DO_NOT_TRACK`, and the report it lays down is `{}`.

*Amended 2026-11-30: clang-tidy is now hermetic-llvm's, LLVM 23.1.2* (§5, decisions 11 and 12),
the binary Phase 6's MSan toolchain already is, so the 1.9 GB release is no longer downloaded and
`//bazel:clang_tidy.bzl` is gone. Its clang's builtin headers are the tool's data, as they were.
`.clang-tidy`'s families brought four checks new since 22.1.8, and one header it no longer has:

- **`bugprone-signed-bitwise`**, 150 sites on the board's build and 28 on the host's, adopted with
  `IgnorePositiveIntegerLiterals` so that a mask such as `x & 0xFF` is not one. That left 86, fixed
  by making the operands unsigned. Most came through macros: `EPHY_BIT`, which cast to `uint16_t`
  and so was promoted to `int` again, and the `MODEINIT_*`, `ETH_PTP_PPS_*`, `CEIL_TO_4` and
  unique-ID macros. One was undefined behaviour: the NetX Duo driver built the MAC address with
  `opts.mac[2] << 24`, a `uint8_t` promoted to `int`, which overflows for any byte of `0x80` or
  more. The release images are byte-identical; the debug images' Ethernet initialisation compiles
  differently at `-Og`.
- **`portability-no-assembler`**, the eight naked fault handlers, which must read the stacked frame
  before the compiler touches the stack. Adopted, with those exempted by
  `NOLINTBEGIN`/`NOLINTEND` and the reason, so any other inline assembly has to justify itself.
- **`clang-analyzer-security.ArrayBound`**, newly out of alpha: the CLI test's capture buffer
  clamped its write with a length that other files may set, so a bad length would wrap the
  subtraction and run past the end. It now checks the length first.
- **`misc-explicit-constructor`**: the Ethernet model's constructor is `explicit`.
- **No `<sanitizer/asan_interface.h>`**: hermetic-llvm's resource directory has clang's builtin
  headers but not compiler-rt's. `host_arena.c` includes it under ASan only, where the compiler
  must supply it, and otherwise defines the two macros as the header would.

### Phase 5 — cppcheck, as a Bazel aspect, with the real headers

**What.** `aspect_rules_lint`'s cppcheck aspect, with the cppcheck from BCR's `cppcheck` module
(2.20.0, built from source and pinned). Each target is analysed with its own include paths, so
cppcheck sees the HAL, ThreadX, NetX Duo, FreeRTOS and lwIP headers for the first time. That
deletes two workarounds in the current job: the symlink that recreates Bazel's
`standard_output/` include prefix, and the forced `FreeRTOSConfig.h`. The `apt` install and its
floating version go with them.

**BCR's `cppcheck` is broken as packaged, and needs a patch.** Measured 2026-11-28: it builds on
Bazel 9, prints its version, and then refuses to analyse anything — "Failed to load std.cfg. Your
Cppcheck installation is broken" — even when run from its own source directory, where all 51
`cfg/` files sit. The overlay compiles it with `FILESDIR="."` and attaches no `cfg/` data. This is
exactly the failure GI-03 met, where the first "clean run" was cppcheck not starting. Carry a
patch through `single_version_override`, as `patches/` already does for flexPTP and embfmt: add
`cfg/` as data and point `FILESDIR` at it through the runfiles. Then offer the same fix to the BCR
entry.

**To check in the spike:** as read, the aspect passes each target's include paths but not its
defines. If so, the defines the current job passes (`-DSTM32H563xx -DUSE_HAL_DRIVER …`) stay as
explicit arguments; otherwise cppcheck checks every `#ifdef` configuration, which is slower and
noisier.

**Optional, once green:** `--enable=style,performance` and `--check-level=exhaustive`, against a
baseline; and the MISRA addon as an advisory report, never a gate. The rule texts are licensed,
and the checks run with rule numbers only.

**Acceptance.** As today, plus two things: a defect that depends on a HAL macro is caught, which
the current job cannot see at all; and an out-of-bounds write is reported through the
Bazel-built binary. The second is the check that it actually started.

*Done, 2026-11-29.* cppcheck 2.20.0 from BCR, run by `rules_lint`'s aspect beside clang-tidy, in one
`tools/lint/lint.sh` and one CI job, **Lint (clang-tidy, cppcheck)**; the apt job, its include-prefix
symlink and its forced `FreeRTOSConfig.h` are gone. What it took:

- **BCR's cppcheck was broken twice**, and the second time silently (`patches/cppcheck`). The `cfg/`
  defect was as measured above; fixed by building the binary as `bin/cppcheck` with `cfg/` and
  `platforms/` copied beside it, where cppcheck looks through `/proc/self/exe`. That made it run --
  and report nothing on an out-of-bounds write that apt's 2.19 reported, because `--doc` listed 3
  checks of 25: each registers through a static in its own `lib/check*.cpp`, and an ordinary static
  library let the linker drop the 22 nothing referenced. `alwayslink` fixed it. The probe is what
  found it; "it starts" would have passed.
- **Defines, as the spike was to check: the aspect passed none** (`patches/aspect_rules_lint`, five
  lines, as its clang-tidy aspect already does). Each target's own now reach cppcheck -- `ETH_NETXDUO`
  for one firmware, `ETH_LWIP` for the other -- so it checks the configuration built; the arguments
  in `tools/lint/linters.bzl` keep only `__GNUC__`, which GCC builds in, and the platform, now
  `arm32-wchar_t4` (the board's unsigned `char`) where the apt job had `unix32`.
- **Clean on the board's build**: 31 targets, no findings. The probes: an out-of-bounds write is
  reported; and an array sized by `ETH_MAX_PACKET_SIZE` (1528, defined only in the HAL's Ethernet
  header) and indexed at that size is reported as `Array 'b[1528]' accessed at index 1528` -- where
  the apt job's cppcheck, with its flags, returns 0 on the same file.
- **The host's build too**, as decided after Phase 4: `clang_tidy_host` and `cppcheck_host`, over
  every first-party target the host builds, GoogleTest files included (`--platform=unix64`, so the
  64-bit `uintptr_t` the apt job had to exclude for is read right). clang-tidy needed `-fanalyzer`
  dropped from what it is handed (the same patch); and five in-tree test libraries that compile
  flexPTP's or ARM's sources are now `no-lint`, like their firmware counterparts. With the tests:
  335 clang-tidy findings, 306 of them GoogleTest's idioms -- every `TEST()` registers through a
  static (176), fixtures keep `optional<>`s emplaced in `SetUp()` (72) and public members (27) --
  turned off for the host only, with const-correctness. Fixed: one real defect, in
  `test_blocking_fifo.cpp` (`clang-analyzer-core.StackAddressEscape`): on a timeout the test
  returned while its drain thread was still writing into the test's stack and the fixture's FIFO;
  a guard now ends the thread first. Twenty diagnostics' `fprintf`s are `(void)`, three
  multiplications are done in the type they are used in -- and cppcheck then caught the `%u` that
  left in `host_arena.c`'s message, fixed to `%zu`. Two deliberate `#include "….c"` test rigs and
  FreeRTOS's C-style-cast macro carry inline suppressions with their reasons. A NULL dereference
  added to a host shim fails the host lint.

The firmware is untouched by all of it: both images in `dbg` and `opt` are byte-identical to those
Phase 9 verified on the board.

### Phase 6 — MSan, with our own instrumented libc++

**The gap.** No current tool checks uninitialised reads at run time. Statically there is
`-Wanalyzer-use-of-uninitialized-value` on the host units and cppcheck's `uninitvar`. GCC's
`-Wmaybe-uninitialized` only fires with optimisation, so only the `opt` ARM build sees it.

**What.** An opt-in `--config=msan` that uses `toolchains_llvm` (1.13.0, BCR) as the host C++
toolchain, through `--extra_toolchains` in that config only, with `--features=msan`. Everything
else keeps GCC. Since 1.13.0 its `msan` feature swaps in an instrumented libc++, supplied with
`libcxx_url` and `libcxx_sha256`, and keeps build tools uninstrumented, because exec builds use
`--host_features`. It fails loudly on an unsupported target rather than producing an
uninstrumented build.

**The instrumented libc++ is ours.** GCC has no MemorySanitizer, and no official prebuilt
instrumented libc++ exists; `toolchains_llvm`'s README points at a third-party tarball. Instead:

1. A script committed here builds libc++, libc++abi and libunwind from the LLVM source matching
   the pinned LLVM version, with `-DLLVM_USE_SANITIZER=MemoryWithOrigins` (the recipe
   `toolchains_llvm` documents), and archives `lib/` and `include/`.
2. The tarball is hosted as a release asset on this repository and pinned by sha256. Publishing
   it is an outward-facing step, confirmed with the maintainer when it happens.
3. Bumping LLVM means re-running the script. The sha256 pin makes a mismatch a fetch error, not
   a silent mix of versions.

GoogleTest, flexPTP, both RTOS host ports and first-party code are all compiled under it, which
is what MSan requires.

**Risks, to settle on the first run.** MSan is stricter about uninstrumented code than ASan:
anything reaching a non-instrumented library (glibc is intercepted; anything else is not) reports
falsely. The RTOS host ports' signal handling, and the `MAP_32BIT` arena with `-no-pie`, worked
under ASan but are untested under MSan. The arena should be fine — low addresses are application
memory in MSan's x86-64 layout — but measure it.

**Acceptance.** All C/C++ tests pass under `--config=msan`; an uninitialised read added to a
first-party unit, through a branch, is reported with its origin. The job gates once it is clean.

**Fallbacks**, if MSan cannot run part of the suite: Valgrind memcheck
(`--run_under=valgrind`) for that part, and `-ftrivial-auto-var-init=pattern`, which makes
uninitialised stack reads deterministic so existing assertions trip over them.

*Done, 2026-11-29; its toolchain replaced on 2026-11-30.*

**First, `toolchains_llvm`, as planned**, on a distribution of this project's own (§5, decisions 8
and 9). It used 1.3 GB unpacked from the 1.9 GB release, and a libc++ instrumented at fetch time
with the host's `cmake` and `ninja`. It also used mold in place of the release's `lld`: `lld` is
linked against `libxml2.so.2` and ICU 74, which CI's ubuntu-26.04 no longer has, and it would not
start there. This machine had both left over from an older release, so only CI showed it. That
setup worked, and was green on CI. It was also a 170-line repository rule to keep in step with
`toolchains_llvm`'s BUILD template, and three things the host had to supply.

**Then hermetic-llvm** ([`llvm`](https://github.com/hermeticbuild/hermetic-llvm) 0.8.27 on BCR),
measured in a scratch workspace and then here (§5, decision 10):

- **No host dependencies.** Its LLVM is one statically linked binary, a 37 MB download,
  checksummed and attested, so there is no host library to be missing and no host tool needed at
  fetch.
- **libc++ instrumented as part of the build.** It builds libc++, compiler-rt and glibc's link
  stubs from source for each sanitizer setting, so under `--@llvm//config:msan` libc++ is built
  with MSan. Its own tests assert that the standard library raises no false positives.
- **Confined to `--config=msan`.** That configuration registers two of its 676 toolchains, the
  x86-64 Linux compiler and its runtimes, and sets `--@llvm//config:msan`. That setting
  instruments the target configuration only; `host_msan`, which is not set, would instrument the
  build tools too.
- **Origins and line tables come from the script.** Neither is a setting of its, so
  [`tools/sanitizers/msan.sh`](../tools/sanitizers/msan.sh) passes
  `-fsanitize-memory-track-origins` and `-gline-tables-only` as `--copt`, which also reach the
  runtimes, with `--strip=never`. It points MSan at the toolchain's own
  `@llvm//tools:llvm-symbolizer`.
- **The cost is time, once.** The first build compiles its runtimes from source: 6 min 34 s for
  the whole suite on 8 cores, against 1 min 36 s before, and cached like any action after that.
  The module graph also grows from 50 to 55 modules
  ([bazel_decisions.md §2.4](bazel_decisions.md#24-the-static-analysis-modules-d2-amended)).

clang rejects `-fanalyzer`, so `HOST_ANALYZER` moved to `lib/host_analyzer.bzl` with a clang case,
and replaced the four literal `-fanalyzer` options. Both toolchains match x86-64 Linux only, so the
board's build still resolves to the ARM GCC: all twelve firmware images are byte-identical, built
normally or under `--config=msan`, both before and after the switch. The script runs the C/C++
tests only, for the reason `--config=asan` does, and a CI job runs the script.

**All 20 C/C++ tests pass under it, with no reports.** That includes the risks named above. Real
ThreadX on pthreads, the FreeRTOS POSIX port and its guard-page heap, and the `MAP_32BIT` arena
with `-no-pie` all run unchanged, as they did under the first toolchain.

**Probes**, each reverted:
- An uninitialised `bool`, decided by a branch in `eth_link_state_update()`, fails
  `eth_link_state_test`. MSan gives the use at `eth_link_state.cpp:30:16`, and the origin as "an
  allocation of 'first_poll' in the stack frame", at `:6:5`.
- An uninitialised size in `bfifo_read()` fails `test_blocking_fifo`, which runs on the ThreadX
  host port. The report gives `blocking_fifo.c:193:25` for the use and `:186:5` for the
  declaration.

**What it cannot see**, beyond what any run-time check cannot: memory that counts as written
without being written. The `MAP_32BIT` arena zeroes what it hands out, as `calloc()` does, so a
descriptor field the driver reads before anything set it reads as zero and is not reported. The
same holds for anything carved from static storage, which is zero-initialised: the kernels' pools,
and FreeRTOS's heap where it is an array. A block recycled from a pool counts as holding whatever
its last user wrote. MSan sees the stack, `malloc()` and `new`.

### Phase 7 — on the board: UBSan in trap mode, and stack bounds

[testing_architecture.md](../projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo/docs/testing_architecture.md#known-gaps)'s
first known gap is that the host tools never see the ARM code generation. These checks do.

- **UBSan, trapping, on a `dbg` image.** `-fsanitize=undefined -fsanitize-trap=undefined` needs
  no runtime library: each check compiles to a `udf` instruction (verified, 2 traps in a probe
  and 0 `__ubsan` symbols), so undefined behaviour becomes a UsageFault (or a HardFault, if it
  escalates) and both handlers end in `fault_report()`, which prints the stacked PC — the trapping
  instruction. Run the HIL suite against it. Measure image growth first;
  there is room in 2 MB of flash, but measure rather than assume.
- **Static stack bounds.** `-fstack-usage` and `-fcallgraph-info=su` give each function's frame
  and the call graph, and from those a worst-case depth per thread to set against the configured
  stacks — the 2 KB CLI thread and the rest. Today stack sizing is runtime high-water marks
  (`osinfo`) and ThreadX's `dbg`-only stack checking; this adds the bound those cannot give. A
  small script over the `.su` and `.ci` files, or `-Wstack-usage=N` as the first, crude version.
- **`-fstack-protector-strong` on `dbg` images**, with `__stack_chk_guard` and
  `__stack_chk_fail` supplied in `runtime/`. Optional.

*Done, 2026-11-30: the UBSan image, the stack bounds and the stack protector.*

**What.** A feature of the ARM toolchain, `ubsan_trap`, in
[`toolchain/BUILD.bazel`](../toolchain/BUILD.bazel), on a `dbg` image:

```bash
bazel build --config=dbg --features=ubsan_trap //projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo:flexptp-demo
```

- **The whole image**, on every compile action, so vendored code too: ThreadX, NetX Duo, FreeRTOS,
  lwIP, the HAL and flexPTP. First-party code alone was tried first, and both firmwares passed
  S8 with it. The whole image is the one that found something (§5, decision 13).
- **`fault_report()` names the cause.** The feature defines `UBSAN_TRAP`, and in such an image
  a UsageFault with `UFSR.UNDEFINSTR` set is reported as a failed check, with the stacked PC that
  `addr2line` turns into a line.
- **`-Wsign-conversion` stays a warning in it.** The instrumentation stops GCC folding a shift
  in CMSIS's `mpu_armv8.h:198`, which every other build compiles without a word.
- **Size.** Text grows from 154 to 217 KB on the ThreadX image (+41%), and from 161 to 215 KB on
  the FreeRTOS one (+34%), of 2 MB of flash.
- **CI builds both** in the `dbg` Build jobs and uploads them, now as the checked image, with the
  stack protector below. Running them is the bench's:
  `tools/hil/run.py --flash IMAGE --elf IMAGE --stage S8`.

**What it found.** Five defects, none in first-party code's own arithmetic. Two are undefined
behaviour in vendored code, one each firmware's first S8 trapped on; both are carried as patches
with READMEs and drafted for upstream ([`tools/upstream/README.md`](../tools/upstream/README.md#the-fixes-the-boards-ubsan-image-found)).
The other three are in `mac_drv.c`, the receive path both firmwares share, and are not
undefined behaviour. The instrumented code is slower, and under `ptp_flood` that let the ring fill
before the receive interrupt ran, and held it long enough to open two races.

| | Where | What | Found as | Fixed by |
|---|---|---|---|---|
| 1 | NetX Duo, `nx_link.c:737` | `data_ptr[2] << 24` on a promoted `UCHAR` shifts into the sign bit for any byte of `0x80` or more, which every broadcast frame has | the ThreadX image trapping on the first ARP after link-up | [`patches/netxduo`](../patches/netxduo/README.md) |
| 2 | ST's CMSIS-RTOS2 wrapper over ThreadX | queues copy whole words, so a 1-byte message was read 4 bytes at a time past the sender's end and **written 3 bytes past the receiver's**, as `ULONG`s from any alignment. flexPTP's notification queue carries exactly that | the ThreadX image trapping on the misaligned load in `tx_queue_send.c:139` at `flexptp` | [`patches/cmsis_rtos_threadx`](../patches/cmsis_rtos_threadx/README.md), and a host test against the real kernel that fails without it, under ASan too |
| 3 | `ETHHW_ProcessRx()` | the backward scan for the oldest descriptor had no bound, and a ring the DMA had filled before the interrupt ran sent it round for ever, inside the interrupt | the FreeRTOS image wedged by `ptp_flood` | [F81](../projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo/docs/port_review.md#f81--ethhw_processrxs-backward-scan-had-no-bound-resolved) |
| 4 | `ETHHW_ProcessRx()` | a context slot the receive thread still held was taken as written: the frame went up unstamped and its timestamp was orphaned. These were the equal strays every flood produced, which `mac_drv.h` had called designed behaviour | the stuck ring read over SWD | [F82](../projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo/docs/port_review.md#f82--a-context-slot-the-receive-thread-still-held-was-taken-as-written-resolved) |
| 5 | `ETHHW_RestoreRXDesc()` | the DMA could fill a restored descriptor before its in-flight marker was cleared, and the receive interrupt then passed over it for good; under a flood the ring filled with such frames and reception stopped | a trace of the receive interrupt, kept in RAM and read over SWD | [F83](../projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo/docs/port_review.md#f83--a-restored-descriptor-could-be-filled-before-its-in-flight-marker-was-cleared-resolved) |

Each of 3–5 has a host test that fails without its fix. The Ethernet model now also refuses to
write a descriptor the application owns, since the DMA never does.

**On the board, S8:**

| Image | S8 | `ptp_flood`: `rx.ts_deferred` | `rx.ts_stray` |
|---|---|---|---|
| `opt` ThreadX | 14 of 14 | 1 491 572 | 0 |
| `opt` FreeRTOS | 13 of 13, `threads` skipped | 162 467 | 0 |
| `dbg` ThreadX | 14 of 14 | 364 547 | 0 |
| `dbg` FreeRTOS | 13 of 13, `threads` skipped | 149 319 | 0 |
| UBSan ThreadX | 14 of 14 | 228 315 | 0 |
| UBSan FreeRTOS | 13 of 13, `threads` skipped | 135 227 | 0 |

`threads` is skipped on every FreeRTOS image because its `osinfo` does not list them. Before these
fixes, the UBSan ThreadX image trapped at the first ARP and again at `flexptp`, and the UBSan
FreeRTOS one never received again after the flood. The floods ran at 78–81 Mbit/s for 120 s.

**What it cannot see.** Only the paths S8 drives are checked, as for any run-time check.

#### Stack bounds

**What.** [`tools/stack/`](../tools/stack/README.md): a test per firmware image,
`//tools/stack:threadx_test` and `:freertos_test`, that bounds every thread's stack and the main
stack from the linked ELF and fails on a bound, plus 10%, over its stack (§5, decision 15). The
README has the method. In short:

- **Frames** come from each function's own instructions, and **calls** from its `bl` and `b`.
- **Indirect calls** are resolved by a committed table per firmware.
- **A thread's bound** adds what the core pushes when an interrupt arrives (108 bytes, with the
  FPU's registers) and what the kernel saves to switch it out (100 bytes on ThreadX, 104 on
  FreeRTOS).
- **The main stack** adds one handler per priority level over the reset path.

It reads the image, not the sources, so vendored code, newlib and hand-written assembly are all in
it. That is why it is not `-fstack-usage` and `-fcallgraph-info`, as first planned: they see only
what is compiled here, not newlib or the kernels' assembly, and record no targets for an indirect
call either. It runs on the fastbuild images under `bazel test //...`, and on `dbg` and `opt` in
the CI Build jobs, since inlining moves frames.

**The tables.** On ThreadX, 73 functions call through a pointer and 150 have their address taken,
across `dbg` and `opt`; on FreeRTOS, 76 and 145. An indirect call the table does not resolve fails
the test, and so does an address-taken function it does not account for, so neither can be added
without a line in the table. Two lwIP recursions are bounded, each with the reason it stops. The
interrupt priorities are the ones `irq_prio` asserts on the board, and a unit test holds the two
in step.

**What it found.**

- **F84**: newlib's assert would overflow the CLI's stack and then print nothing. Its only callers
  are newlib's big-integer allocation checks, behind `strtod()`; it prints through
  `__sbprintf()`, whose frame is 1 160 bytes, to a stream that goes nowhere. A first-party
  `__assert_func` reports through the panic channel instead, and the bound fails without it.
- **The CLI's stack and the FreeRTOS main stack were too small for their bounds**: the CLI at up
  to 2 016 bytes of its 2 KB, and the main stack at 2 128 of its 2 KB. Both are raised, to 2.5 and
  3 KB (§5, decision 16). The linker script is shared, so ThreadX's main stack is 3 KB too.

**On the board.** S8 passes on all six images again, with these changes. After it, `swd.py
stacks` gives every thread's measured use, and every one is under its bound. The release images:

| ThreadX | bound | stack | used after S8 |
|---|---|---|---|
| init | 688 | 2 048 | 388 |
| serialio | 356 | 2 048 | 192 |
| cli | 2 016 | 2 560 | 1 136 |
| rx | 888 | 2 048 | 336 |
| phy | 728 | 1 024 | 388 |
| ptpts | 688 | 1 024 | 276 |
| ptp | 1 368 | 2 048 | 1 212 |
| eth ip | 1 296 | 2 048 | 664 |
| NetX DHCP Client | 1 392 | 4 096 | 584 |
| System Timer Thread | 452 | 1 024 | 228 |
| main stack | 1 768 | 3 072 | not measured |

| FreeRTOS | bound | stack | used after S8 |
|---|---|---|---|
| init | 1 724 | 2 048 | 584 |
| serialio | 436 | 2 048 | 180 |
| cli | 1 892 | 2 560 | 1 088 |
| rx | 580 | 2 048 | 256 |
| phy | 636 | 1 024 | 352 |
| ptp | 1 348 | 2 048 | 1 208 |
| TCP/IP | 1 804 | 3 072 | 516 |
| IDLE | 396 | 520 | 112 |
| Tmr Svc | 756 | 1 040 | 352 |
| main stack | 2 128 | 3 072 | not measured |

**What it cannot see.** The bound is per function, not per path. A function that calls through a
pointer is taken to call every target listed, each at its deepest. So the CLI's deepest chain is
counted through the network driver's initialisation, which only the stack's own setup takes, and
the FreeRTOS ETH handler through a `MSG()` that refuses to run in an interrupt. The main stack's
bound assumes every handler level can nest on `main()`'s deepest call, which FreeRTOS's masking
of interrupts before the scheduler starts rules out. And the bound is only as sound as the tables:
a target missing from a list that is already there is the one mistake the tool cannot see.

#### The stack protector, in the checked image

**What.** A second toolchain feature, `stack_protector` (`-fstack-protector-strong`), on the
whole image, and `--config=checked` in `.bazelrc`, which builds it with `ubsan_trap` as one checked
image for the bench (§5, decision 17):

```bash
bazel build --config=checked //projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo:flexptp-demo
```

Every function with an array or a local whose address is taken gets a canary below its return
address, checked on the way out: 127 of them on ThreadX, 118 on FreeRTOS. newlib is prebuilt and
is not covered. The two symbols the instrumentation needs are the runtime's
(`lib/runtime/stack_protector.c`):

- **`__stack_chk_guard`**: a constant in flash, a terminator canary (NUL, LF, 0xFF, CR), valid
  before `.data` is copied and impossible to overwrite. It is there to catch bugs, not to resist an
  attacker.
- **`__stack_chk_fail()`**: reports through the panic channel, with the address of the function
  whose frame it was, and halts. newlib's own reports through `write(2)`, which goes nowhere here.

Both are linked into every image and dropped from any that does not use them: the `dbg` and `opt`
images are byte-identical with and without the file. The CI Build jobs build the checked image
instead of the UBSan one, and upload it.

**Probed on the board**, each probe reverted. A 16-byte `memset()` into an 8-byte local buffer in
`osinfo`, on a checked image, halts with the report and the address in `os_info`. The first time,
the report came out chopped into `osinfo`'s own output: finding
[F85](../projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo/docs/port_review.md#f85--a-panic-raised-in-a-thread-came-out-chopped-into-the-consoles-own-output-resolved),
a panic raised in a thread with interrupts still on, which the heap's exhaustion halt had had all
along. A call to `__assert_func()`, on an ordinary `dbg` image, reports the expression, file, line
and function.

**What it found.** Both checked images failed S8 at first: starting flexPTP halted the board in
a UBSan trap at the first PTP message, in `FLEXPTP_ntohll()`. It reads a char array through a
`uint64_t` pointer, misaligned for one, and the canary had moved the array off the 8-byte
boundary it happened to sit on with UBSan alone; GCC proved the load misaligned and compiled the
trap in its place. Finding U18, a flexPTP patch (`0018`, `memcpy()` instead) with an upstream
draft, as decision 13 has it; the release images are byte-identical with it.

**On the board,** S8 passes on both checked images with U18.

### Phase 8 — fuzzing the parsers (optional)

Run coverage-guided fuzzers under ASan and UBSan over the network-facing parsers: flexPTP's
receive path (`rx_validation_test`'s engine harness is most of a fuzz target already),
`eth_framer` and `ptp_ts_codec`. `tools/hil/ptp_fuzz.py` throws chosen malformed packets at the
board; a host fuzzer explores far more of the input space. `rules_fuzzing` is on BCR but is a
new module under D2 ([§0](bazel_migration.md#0-decisions-taken)), and libFuzzer wants clang —
which Phase 6's `toolchains_llvm` config provides.

*Done, 2026-12-01* (decisions 18–20). [`tools/fuzz/README.md`](../tools/fuzz/README.md) says how
to run it.

**What was built.** `rules_fuzzing` 0.8.0's `cc_fuzz_test`, with libFuzzer, ASan and UBSan from
hermetic-llvm -- the MSan toolchain, which builds their runtimes from LLVM's source, about 8
minutes on a cold cache -- under `--config=fuzz`; rules_fuzzing only chooses the engine.
`tools/fuzz/defs.bzl`'s `fuzz_test()` adds to each target an ordinary library for its harness, so
the lint and the warning gates reach it, and a seed generator with a test that the committed seeds
are what it writes. UBSan is made fatal inside the binary (`fuzz_support.c`), since hermetic-llvm
compiles it recoverable and a fuzzer would otherwise keep an input that triggers it.

| Target | Feeds | Checks beyond the sanitizers |
|---|---|---|
| `patches/flexptp/test:ptp_engine_fuzz` | flexPTP's real engine, as patched, OS-less: datagrams on either transport at any receive time, heartbeats, setting changes; seeds recorded against a simulated master, so the fuzzer starts slaved, mastering, or in gPTP | a bound on what the engine transmits per step; and `ptp_engine_replay_test`, that every seed replays its session and none depends on what ran before it |
| `lib:mac_drv_ring_fuzz` | `mac_drv.c` against the DMA model: frames, late and stray timestamps, transmits, the receive thread holding frames, interrupts masked, and DMA writes at the driver's own barriers | a reference of both rings: each frame up once, in order, with its own bytes and timestamp; each transmit timestamp to its callback once, in order |
| `patches/flexptp/test:console_fuzz` | `lib/cli/cli.c` with flexPTP's commands registered on it, typed a few bytes per receive interrupt | stopping flexPTP leaves the CLI's table empty; `console_uut_test`, that a typed line reaches a handler at all |
| `lib:eth_framer_fuzz`, `lib:ptp_ts_codec_fuzz` | the framer's header and appends; the codec's headroom and alignment | references, byte for byte |

**What it found.** Four defects, each in its first minutes on a target, and each fixed with a test
that fails without it; the input that found it is kept in the target's corpus as a crash file.

- **U19**, flexPTP: `ptp_logi2ms()` indexed its table of periods with an Announce's or a Sync's
  `logMessageInterval` unchecked -- up to 244 bytes past either end -- and 4, a 16 s interval in
  the default profiles' range and flexPTP's own maximum, read its terminating zero: a master
  timed out between its Announces. Patch `0019`.
- **U20**, flexPTP: a far-future timestamp overflowed the `int64_t` nanosecond arithmetic,
  undefined behaviour at four sites. Patch `0020` makes it wrap (decision 21 below).
- **U21**, flexPTP: `hextoclkid()`, behind `ptp master prefer`, shifted a `uint64_t` by 64 on a
  seventeenth hex digit -- from the console. Patch `0021`.
- **F86**, this project's driver: transmit timestamps went out newest first once 32 768 frames
  separated them from the last dispatch, the int16 distance from `txCntAcked` having no bound.
  Now ordered by age back from the newest frame, which cannot wrap.

The harnesses found three defects of their own on the way, each before it could mislead: an
unsequenced pair of reads in the first input reader (GCC's replay and clang's fuzzer could have
read the same corpus differently; the lint caught it), a C++ enum given a value outside its range,
and flexPTP's settings surviving a restart, so that one input's profile became the next one's.

**Measured.** After the fixes: the engine target ten minutes, 149 000 inputs, 2229 edges; the ring
target five minutes, 116 000 inputs; the console five minutes, 412 000 inputs; nothing further.
With the fixes removed one at a time, each target's crash file fails its replay under
`--config=asan`, and reintroducing NX-01 or F61 fails the ring target's seeds alone.

**On the board,** S8 passes on all six images -- release, debug and checked, both firmwares -- with
U19-U21 and F86 (build IDs in testing_architecture.md's latest verification).

**In CI.** The corpus replay is a test like any other: the Tests, Sanitizers and MemorySanitizer
jobs run it, the latter two selecting the fuzz targets by tag beside `cc_test`.
`.github/workflows/fuzz.yml` fuzzes every target for five minutes nightly and on demand, keeping
the corpora in the Actions cache; a failure uploads the input and does not block a push.

---

### Phase 9 — the ARM compiler: `15.3.rel1` to `15.3.rel2`

Added 2026-11-28; its position in the order is still to be decided. Arm's newest release is
`15.3.rel2` (2026-10-12); there is no GCC 16 from Arm yet. The two source manifests differ in one
line: **binutils** (`e046e539…`, was `609397ff…`). GCC (`7909a9f8…`), newlib and glibc are the same
commits, so the compiler's code generation and diagnostics should not move; the assembler and
linker do. The x86-64 archive is published with sha256 `463df966…12ca30037a`, which is checked
against Arm's `.sha256asc` before it is pinned.

**What.** Bump the `http_archive` in `MODULE.bazel` (URL, `strip_prefix`, sha256). Then:

- every first-party object of both firmwares in `dbg` and `opt` should be byte-identical, because
  GCC is unchanged — measured the way Phase 2 measured the `flexptp_library` split; a difference
  is the finding;
- the linked images are expected to differ (a new linker): compare them function by function,
  and read the link output for new warnings (Phase 3, item 5);
- the `-Werror` and `-fanalyzer` gates, the C++ rules and `bazel test //...` in all three modes;
- the board: S8 on both firmwares, release and debug (`tools/hil/matrix.sh`), because a linker is
  part of what the image is.

**Acceptance.** All of the above green, the measurements recorded in the commit, and
testing_architecture.md's latest-verification section updated.

*Done, 2026-11-29* (decided that day to come before Phase 5). The archive's sha256 was checked
against Arm's `.sha256asc` before it was pinned (the digest's tail quoted above was wrong before
this, and is corrected). Then:

- **rel2 is a rebuild, as far as this project can tell.** The source-manifest difference above
  could not be confirmed from the archive: the manifests it ships are configure options only, and
  rel1's and rel2's are byte-identical. GCC reports `15.3.1 20260627` in both and binutils
  `2.45.1.20260126` in both; only Arm's build number moves, `arm-15.149` to `arm-15.181`.
- **Every first-party and vendored object is identical**, all 964 in each of `dbg` and `opt`,
  once `.comment` -- where GCC writes its release name -- is set aside. So no gate could move, and
  none did: zero warnings, `-fanalyzer` clean, the lint clean, the vendored survey at 29 warnings
  (two fewer than phase 3's 31, both the `month` warning U17 removed).
- **Both images differ in two sections and nothing else**: `.comment`, and the build ID, a SHA-1
  over the image that includes it. Every code, data and debug section is byte-identical; no
  function moved or changed size. On the board that means a new 20-byte build ID and the same
  firmware.
- The link output has no warnings, under `-Wl,--fatal-warnings`; `tools/ci/check_cxx_rules.sh`
  loses its fallback to a `build.sh`-era `toolchains/` copy that named rel1.
- Board, through `tools/hil/matrix.sh` (S8 only; the images are code-identical, so the scenario
  campaign was not repeated): the host suites 30/30 in each mode, then S8 on all four images --
  release and debug ThreadX 14/14, release and debug FreeRTOS 13/14 with the documented `threads`
  SKIP -- each image byte-identical to the one compared above. Build IDs in
  testing_architecture.md's latest verification.

## 4. Not planned, and why

- **TSan.** The only multi-threaded host tests are the real-kernel ones, and both kernels' host
  ports emulate a single core with pthreads and signals, handing control between threads by
  design. TSan would report the kernels' own hand-offs, and it cannot model what concurrency on
  the board actually is: an interrupt preempting a thread on one core. A single
  `--features=tsan` run over the three real-kernel targets would confirm that and could be
  recorded here; it is not worth a job.
- **`scan-build` on its own.** It is the same analyser as clang-tidy's `clang-analyzer-*`
  (Phase 4).
- **CodeQL and Coverity.** Both trace the compiler, which Bazel's sandbox and cache get in the way
  of (it would need `--spawn_strategy=local` and no cache). Reconsider if the repository's CI
  moves to a setup they support natively.
- **`-Werror` on the host build.** D13 is safe because the ARM compiler is pinned by sha256; the
  host compiler is the distro's and moves underneath. `-Wextra` is restored there, as a warning
  (phase 3, item 4).

---

## 5. Decisions taken

Asked and answered on 2026-11-28.

1. **The analysers are pinned through BCR**, not installed from `apt`. That means
   `aspect_rules_lint` to run them, `toolchains_llvm` for clang-tidy, and BCR's `cppcheck` with a
   carried patch (Phase 5). This is **a change to D2**
   ([bazel_migration.md §0](bazel_migration.md#0-decisions-taken)), which allowed six modules, all
   rule sets except `googletest`. `aspect_rules_lint` and `toolchains_llvm` are rule sets, and
   `cppcheck` is a development dependency like `googletest`. D2's entry is amended when the first
   of them lands, not before.
2. **MSan over the whole suite, with an instrumented libc++ built here from the start**, rather
   than a third-party prebuilt or Valgrind first (Phase 6).
3. **The flexPTP UB becomes U15**: a carried patch with a host test, and an upstream branch and
   pull request prepared for review before anything is pushed or opened (Phase 1).
4. **Order:** this plan is committed, then Phase 1 starts. Each phase stops for review before
   anything merges to `main`.

Asked and answered on 2026-11-29, after Phase 4:

5. **`aspect_rules_lint` stays**, with its costs recorded in
   [bazel_decisions.md §2.4](bazel_decisions.md#24-the-static-analysis-modules-d2-amended): Phase 5
   reuses it for cppcheck.
6. **Phase 9 next, then Phase 5.** The compiler bump comes while phase 3's gates are fresh, and
   settles the toolchain before the later phases build on it.
7. **Host-only first-party code gets a clang-tidy aspect with Phase 5**, which needs the same
   split of targets for cppcheck; until then it is a recorded gap (§6).

Asked and answered on 2026-11-29, in Phase 6, once each option had been measured:

8. **MSan's clang is a trimmed unpack of the pinned release**, 1.3 GB of its 12.1 GB, handed to
   `toolchains_llvm` as `toolchain_root`, rather than `toolchains_llvm`'s own download of all of it.
   This is the same choice as Phase 4's for clang-tidy.
9. **The instrumented libc++ is built when the toolchain is fetched**, from LLVM's pinned source,
   about 30 s, rather than published as a release asset here. Nothing is published, and the
   library is built against each machine's own glibc. The cost is host `cmake` and `ninja`.

Asked and answered on 2026-11-30, after a spike:

10. **hermetic-llvm replaces that toolchain** for `--config=msan`. It is a statically linked LLVM
    that builds an MSan-instrumented libc++ itself, and it removes the trimmed distribution, the
    fetch-time libc++ build, its `cmake` and `ninja`, and the mold workaround. Decisions 8 and 9
    had already been taken, measured and merged. Each of the probes and checks above was repeated
    after the switch.

Asked and answered on 2026-11-30, after Phase 6:

11. **clang-tidy is hermetic-llvm's too**, LLVM 23.1.2: one LLVM for both, and the 1.9 GB release
    no longer downloaded. The checks it adds are taken as Phase 4 took its own, one by one.
12. **Of those, `bugprone-signed-bitwise` is adopted ignoring positive literals**, with its 86 sites
    fixed rather than suppressed, and **`portability-no-assembler` is adopted** with the fault
    handlers exempted.

Asked and answered on 2026-11-30, in Phase 7:

13. **UBSan instruments the whole image**, vendored code included, and what it finds there is
    fixed and carried as a patch with an upstream draft, as U15–U17 were. First-party code alone
    had passed S8 on both firmwares; the whole image trapped in NetX Duo and in ST's wrapper.
14. **ST's CMSIS-RTOS2 wrapper is fixed, not flexPTP**, because the defect is in the adapter's
    contract and every short or misaligned message hits it. The question offered keeping each
    queue's real message size in a `TX_QUEUE_USER_EXTENSION` field; the patch keeps it in a small
    table inside the wrapper instead, so that the fix does not depend on the application's
    `tx_user.h`.
15. **Stack bounds are a sound bound over the linked image**, with a committed table resolving
    each indirect call, rather than `-Wstack-usage` or a lower bound that ignores indirect calls.
    Nothing in the firmware changes for it.
16. **The CLI's stack and the main stack are raised**, to 2.5 KB and 3 KB, rather than the bound
    tightened with claims about when interrupts can nest, or its margin dropped. 512 bytes of each
    kernel's pool and 1 KB of SRAM1 buy a bound that passes with no further claim to check.
17. **The stack protector goes into one checked image with UBSan** (`--config=checked`), on the
    whole image, rather than onto every `dbg` image or not at all. The `dbg` and `opt` images stay
    as they are, and the bench runs one extra image, not two.

Asked and answered on 2026-12-01, at the start of Phase 8, after a spike of each option:

18. **The fuzz targets are `rules_fuzzing`'s `cc_fuzz_test`**, from BCR, rather than a macro of this
    project's own around the same libFuzzer. Both were built and run first: libFuzzer comes from
    hermetic-llvm either way, so the fuzzer is pinned through BCR in both; the choice was the rule
    set around it. A D2 change ([bazel_decisions.md §2.4](bazel_decisions.md#24-the-static-analysis-modules-d2-amended)).
19. **Four targets**: flexPTP's receive engine, the MAC driver's DMA rings, the CLI's line editor,
    and `eth_framer` with `ptp_ts_codec`. The plan had named the first and the last two; the
    question said the last two were too small for a fuzzer to add much, and that the rings and
    the CLI had the defect history (NX-01, F81, F82; N8, N12).
20. **The corpus replay gates; the fuzzing itself does not.** Each target's committed corpus is
    replayed by the Tests, sanitizer and MemorySanitizer jobs, deterministically. Open-ended
    fuzzing runs in a workflow of its own, nightly and on demand, a time box per target with the
    corpus kept between runs, and a crash fails that workflow without blocking a push.

Asked and answered on 2026-12-01, in Phase 8, once both fixes had been prototyped:

21. **U20 makes flexPTP's time arithmetic wrap**, in `uint64_t`, rather than dropping on receive
    any message whose timestamp's seconds exceed 32 bits. The drop was prototyped and left nothing
    for UBSan either; wrapping was chosen because it changes no result a valid timestamp gives and
    drops nothing that was accepted before. A nonsense timestamp still yields a nonsense offset,
    as any bad time from a misbehaving master does.

## 6. What stays uncovered

- **Custom allocators hide memory errors from ASan**: ThreadX byte pools, NetX Duo packet pools
  and FreeRTOS heap_4, and inside the `MAP_32BIT` arena an overrun from one frame buffer into the
  next (Phase 1b guards the ends of each allocation, not the buffers within one). The guard-page
  heap covers one class in one test.
- **They hide uninitialised memory from MSan too.** The arena zeroes what it hands out, static
  storage starts zeroed, and a recycled pool block holds its last user's bytes, so a read of any
  of them before this user writes it is not reported (Phase 6).
- **Codegen defects** such as F70 and F62 remain bench-only. Phase 7's UBSan image catches the
  UB-shaped subset on the real code generation, not the rest, and only on the paths S8 drives.
- **Concurrency**: interrupt-versus-thread races are a bench problem, as testing_architecture.md
  already says.
- **Stack bounds rest on their tables** (Phase 7). A target missing from an indirect call's list is
  the one mistake `tools/stack/` cannot detect; review of the table covers it. The board's measured
  use, under every bound after S8, is a check on the tables but not a proof.
- **Fuzzing reaches what has a host harness, as the host compiles it.** NetX Duo's and lwIP's own
  parsers are not fuzzed here, nor the NSDs' glue around them, nor the application's commands
  (`cmds.c`), which need the board; and the board's code generation is the checked image's to
  catch (Phase 7). The ring target's concurrency is a model of one core's interrupt -- pending
  until unmasked, and run at the driver's barriers -- not the DMA's real timing, which stays on
  the bench. The open-ended fuzzing is nightly and does not gate; only the corpora do (Phase 8).
- **The host's lint skips GoogleTest's idioms** -- static registration, fixtures' public members and
  their `optional<>`s -- and const-correctness, which the board's build checks. Phase 5.
