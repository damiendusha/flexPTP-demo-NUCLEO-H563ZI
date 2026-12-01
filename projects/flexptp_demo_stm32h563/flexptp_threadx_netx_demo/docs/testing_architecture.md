# Testing Architecture

How this repository is tested, how to repeat that testing, what each layer is *for*, and — the
part that matters most — what each layer cannot tell you. A green suite trusted beyond its reach
is worse than no suite, because it turns an unknown into a false certainty.

This covers **both firmwares** (ThreadX + NetX Duo, FreeRTOS + lwIP), the shared code in
`//projects/flexptp_demo_stm32h563/lib`, the flexPTP patches the build carries, and the tools
that test them. It lives beside the ThreadX firmware for historical reasons only.

## Table of Contents

- [The layers](#the-layers)
- [Build configurations: what "debug" and "release" mean](#build-configurations-what-debug-and-release-mean)
- [The bench](#the-bench)
- [Procedures](#procedures)
  - [1. Every change](#1-every-change)
  - [2. Full verification: the matrix](#2-full-verification-the-matrix)
  - [3. A flexPTP fix](#3-a-flexptp-fix)
  - [4. A dependency bump](#4-a-dependency-bump)
  - [5. Proving a fix: before and after](#5-proving-a-fix-before-and-after)
  - [6. Characterisation and soak](#6-characterisation-and-soak)
- [The layers in detail](#the-layers-in-detail)
- [Reading results](#reading-results)
- [What is reachable, measured](#what-is-reachable-measured)
- [Mutation testing is the entry fee](#mutation-testing-is-the-entry-fee)
- [What CI gates](#what-ci-gates)
- [Known gaps](#known-gaps)
- [Latest full verification](#latest-full-verification)

Companion documents: [architecture.md](architecture.md) (what is being tested) ·
[port_review.md](port_review.md) (the finding log these tests are calibrated against) ·
[`test/README.md`](../test/README.md) (how the driver is compiled for the host) ·
[`tools/hil/README.md`](../../../../tools/hil/README.md) (the hardware harness, its checks and
scenarios) · [`patches/flexptp/README.md`](../../../../patches/flexptp/README.md) (the patches and
their host tests) · [`docs/flexptp_upstream_review.md`](../../../../docs/flexptp_upstream_review.md)
(every campaign's results, dated)

---

## The layers

| # | Layer | Where it runs | Needs | Wall clock | Gates |
|---|---|---|---|---|---|
| 1 | **Host unit tests** — the MAC driver's rings, link state, framer, the NSD logic units, console FIFO, CLI, sbrk bounds; and three fuzz targets' corpora, replayed | dev machine / CI, host compiler | nothing | seconds | every push |
| 2 | **Real kernels on the host** — ThreadX's Linux port and FreeRTOS's POSIX port, under the real CMSIS-RTOS2 wrappers | dev machine / CI | nothing | seconds | every push |
| 3 | **flexPTP's real engine on the host** — its own sources, patched as the firmware fetches them; and two fuzz targets' corpora, the engine's and the console's, replayed | dev machine / CI | nothing | seconds | every push |
| 4 | **Checks on the linked image** — the C++ rules, the per-project file split | dev machine / CI | nothing | seconds | every push |
| 5 | **Tool tests** — the HIL parsers, the SWD readers, OpenOCD discovery and capability, the compile-commands rewrite | dev machine / CI | nothing | seconds | every push |
| 6 | **HIL checks** — `tools/hil/run.py`, 14 checks from build ID to a saturation flood | the board, over serial + SWD | board, cable, host NIC | ~6 min | manual |
| 7 | **HIL scenarios** — `tools/hil/scenario.py`, 20 long scenarios: fix regressions, floods, malformed PTP, stacks, health | the board, the host's ptp4l units | as 6, plus the installed bench | ~55 min per image | manual |
| 8 | **SWD inspection** — `tools/hil/swd.py`: heap, stacks, faults, the console thread, flexPTP's queues | the board, halted for milliseconds | ST-Link | seconds | inside 7, and by hand |

Layers 1–5 are one command, `bazel test //...` — 49 targets, host and target in one graph, so
there is no separate test root to configure. Layers 6–8 need the board.

**The split is not a maturity ladder.** The board layers are not slower versions of the host
ones; they catch disjoint classes of defect. Roughly a quarter of this port's findings were
reachable *only* on hardware ([below](#what-is-reachable-measured)), and so were all three of the
November 2026 FreeRTOS wedges and U14 — none of which any host test could have found, because
each needed real interrupt timing, real memory pressure or a real flood.

---

## Build configurations: what "debug" and "release" mean

Three compilation modes, and **only two of them are what ships**:

| Mode | How | Flags | `DEBUG` | Text (ThreadX / FreeRTOS) | Use |
|---|---|---|---|---|---|
| fastbuild | `bazel build` (no `--config`) | `-Og -g` | no | 150 656 / 165 008 B | the developer default; what most bench work is done on |
| **debug** | `--config=dbg` | `-Og -g3 -ggdb` | **yes** | 158 616 / 165 008 B | the Debug configuration |
| **release** | `--config=opt` | `-O2 -g0` | no | 148 640 / 162 656 B | the Release configuration |

**`DEBUG` is what makes a debug image a debug image**, not the optimisation level. It is defined for every
compile action in `dbg` mode (`toolchain/BUILD.bazel`), vendored libraries included, and two
headers react to it — both ThreadX-side:

| Switch | Debug | Release | Consequence |
|---|---|---|---|
| `TX_ENABLE_STACK_CHECKING` (`tx_user.h`) | on | off | ThreadX's software stack check. The PSPLIM hardware trap is the primary mechanism in both |
| `NX_DISABLE_ERROR_CHECKING` (`nx_user.h`) | off | **on** | Debug links NetX Duo's `_nxe_*` API checks (26 of them); release calls `_nx_*` directly, so a misuse that returns `NX_PTR_ERROR` in debug is undefined behaviour in release (finding NX-02) |
| `NX_ENABLE_PACKET_DEBUG_INFO` (`nx_user.h`) | on | off | 12 bytes per `NX_PACKET`: owner, file and line for a packet that never came back |

Nothing on the FreeRTOS side reads `DEBUG`, so its debug image is fastbuild's code with more debug
information — verified byte-identical in every loaded section but the build-ID note, which hashes
the debug information too. ThreadX's debug image is genuinely
different: 10.7 KB more code. The Bazel migration lost `DEBUG` (CMake applied it as
`$<$<CONFIG:Debug>:DEBUG>`), and from then until 2026-11-27 `--config=dbg` built neither check; it
was found writing this document, by comparing the symbol tables.

**Both shipped configurations are verified on hardware, every time.** They fail differently:

- **Release** is the only mode optimised fully, and two of this port's defects existed only
  where the compiler optimised: F62, a HardFault because the optimiser narrowed a correct word
  read of the UID registers into the byte loads the silicon rejects — the release build had never
  booted, and the `-O0` build was fine — and F70, a bounded transmit wait the optimiser deleted.
  Until 2026-11-28 debug and fastbuild were `-O0`, so neither could show such a defect. They are
  `-Og` now — GCC's level for debugging, which optimises what does not get in a debugger's way,
  and is where F62's narrowing first appeared — so they meet much of that class too; but `-O2`
  optimises further, and a host test compiles different code with a different compiler for a
  different instruction set, so release on the board is still the only place *every* such
  defect can show.
- **Debug** is the only mode with the error checks compiled in. A NetX Duo misuse, a thread stack
  that came close to overflowing without faulting, a leaked packet — debug reports them; release
  carries on with undefined behaviour.

fastbuild sits between the two and is neither, which is why a passing run on a fastbuild image —
what `bazel build` gives you — is a good development signal and **not** a verification.

The host suites are also run in all three modes: the host compiler at `-O2` and at `-O0` genuinely
builds different code, and undefined behaviour one optimiser tolerates the other may not.

---

## The bench

What the board layers need, set up once.

**Hardware.** A NUCLEO-H563ZI (MB1404) with **JP6 on** (it connects PB15 to RMII_TXD1); its
ST-Link USB to the host, which gives `/dev/ttyACM0` and SWD; and an Ethernet cable **direct** to a
host NIC with a PTP hardware clock. This bench uses an Intel i226 (`igc`) on `enp5s0`. Not a
switch: one silently discarded every Delay_Resp here (F42).

**Host software.**

| | |
|---|---|
| Bazel | the version in `.bazelversion`; everything else the build needs it fetches |
| `pyserial` | `pip install pyserial` |
| linuxptp | `sudo apt install linuxptp` — ptp4l 4.x |
| ST's OpenOCD | built by Bazel; nothing to install |
| udev rule | non-root access to the ST-Link; below |

The harness uses `$OPENOCD` if it is set, and otherwise builds `//tools/flash:openocd_exec` — the
OpenOCD `bazel run …:flash` uses — so the two cannot differ. It must be ST's fork: upstream
0.12.0 cannot program an STM32H5. The first run builds the fork from source, which is minutes.
What does need doing by hand, once per machine, is the udev rule:

```bash
sudo cp "$(bazel info output_base)/external/+openocd+openocd_src/contrib/60-openocd.rules" /etc/udev/rules.d/
sudo udevadm control --reload-rules && sudo udevadm trigger
```

**The bench services, installed once** — DHCP for the board and the three ptp4l roles, so that
afterwards nothing needs sudo:

```bash
sudo tools/hil/privileged/install.sh
```

That installs `flexptp-hil-dhcp`, `flexptp-ptp4l-default`, `flexptp-ptp4l-gptp` and
`flexptp-ptp4l-slave`, a polkit rule letting one user start and stop exactly those four, and a
NetworkManager profile pinning `192.168.2.1/24` on the interface. The scenarios start the unit
each needs and restore the default grandmaster afterwards. See
[`tools/hil/README.md`](../../../../tools/hil/README.md#network-checks-need-the-host-set-up-once).

**Check the bench before trusting it.**

```bash
systemctl start flexptp-hil-dhcp flexptp-ptp4l-default
tools/hil/run.py --flash bazel-bin/projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo/flexptp-demo.elf --stage S0
```

S0 passing means the board flashes, boots, answers on the console, gets an address, pings, and
synchronises to the host. A failure here is almost always the bench, and the
[symptom table in host_ptp_setup.md](host_ptp_setup.md#if-nothing-happens) is the place to start.

---

## Procedures

Each procedure says what to run and what must hold. Results are tied to images by **build ID**:
every image carries a SHA-1 of its contents, `osinfo` prints it, and both runners compare it with
the ELF they were given — a run against a board holding a different image fails, and a scenario
run refuses to start. Record the build ID with every result.

### 1. Every change

```bash
bazel test //...
bazel test --config=asan $(bazel query 'kind(cc_test, //...)')     # ASan, LSan, UBSan
tools/sanitizers/msan.sh                                           # MSan
bazel build //projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo:flexptp-demo \
            //projects/flexptp_demo_stm32h563/flexptp_freertos_lwip_demo:flexptp-demo-freertos
```

The sanitizer run is the only thing that sees undefined behaviour GCC happens to compile
correctly — U15 and the `sysmem_bounds` negation were both invisible to every other test here.
The MSan run is the only one that checks, as the code runs, that no branch, address or system call
depends on a value never written. It also compiles the host build with a second compiler, clang,
so code that only GCC accepts shows there too.

If the change touches firmware, also run S8 on each affected firmware, on the image just built:

```bash
tools/hil/run.py --flash bazel-bin/projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo/flexptp-demo.elf --stage S8
tools/hil/run.py --firmware freertos --flash bazel-bin/projects/flexptp_demo_stm32h563/flexptp_freertos_lwip_demo/flexptp-demo-freertos.elf --stage S8
```

and the scenarios that exercise what changed (`tools/hil/scenario.py --list`). Code in
`//projects/flexptp_demo_stm32h563/lib` is in **both** firmwares; test both.

### 2. Full verification: the matrix

Before a release, before pushing a firmware or dependency change, and after anything that could
plausibly change timing or memory: **both firmwares × release and debug**, each through the host
suites, S8 and every scenario. One command:

```bash
tools/hil/matrix.sh
```

[`tools/hil/matrix.sh`](../../../../tools/hil/matrix.sh) does, in order:

1. `bazel test //...` in fastbuild, `--config=opt` and `--config=dbg`;
2. builds the four images, copies each to `build/matrix-<date>/<config>-<firmware>.elf`, and
   records its build ID and size in `images.txt`;
3. for each image: `run.py --flash <elf> --elf <elf> --stage S8`, then
   `scenario.py --elf <elf> all` — skipping the scenarios for an image that failed S8;
4. writes every console log, every JSON report and a `summary.txt`, and exits 0 only if
   everything passed.

About **4½ hours** with the board attached: release ThreadX ~55 min, release FreeRTOS ~65, the
same again for debug. Options run a subset — `--configs opt`, `--firmwares threadx`,
`--stage S0`, `--scenarios fixes` (a preset, or scenario names, or `""` for none), `--build-only`,
`--skip-host`. A quick confidence pass of the script itself:

```bash
tools/hil/matrix.sh --skip-host --configs opt --firmwares threadx --stage S0 --scenarios health
```

**What must hold:**

| Step | Pass |
|---|---|
| host suites, all three modes | every target passes |
| S8, ThreadX | 14/14, exit 0 |
| S8, FreeRTOS | 13/14 with exactly one SKIP, `threads` (FreeRTOS's `osinfo` does not enumerate threads); the runner exits 3, "incomplete", and `matrix.sh` accepts that one skip and no other |
| scenarios, ThreadX | 18 scenarios (`u4` and `pup` are lwIP-only), 0 FAIL |
| scenarios, FreeRTOS | 20 scenarios, 0 FAIL |

`OBSERVED` lines are recorded, not judged: they are behaviour measured on every image including
the pre-session baseline — the CLI starved during a saturation flood, ptp4l losing the board
during one — and asserting them would make the suite permanently red on healthy firmware. What is
asserted is what must hold *afterwards*. See
[`tools/hil/README.md`](../../../../tools/hil/README.md#pass-fail-and-observed).

Keep the results directory. The ELFs are what `swd.py` needs if anything has to be read back
later, and the build IDs are what the board's results mean.

### 3. A flexPTP fix

The firmware carries upstream fixes as patches, applied by the Bazel fetch
([`patches/flexptp/README.md`](../../../../patches/flexptp/README.md)). A new one is tested at
four levels:

1. **On the host, with and without it.** A test in `//patches/flexptp/test` that drives flexPTP's
   real engine into the defect, and fails without the fix:

   ```bash
   C=~/git/flexPTP-fixes                     # the working clone; see tools/upstream/README.md
   git -C $C checkout series/rc26~1          # the stack without the newest fix
   bazel test --override_repository=flexptp=$C //patches/flexptp/test:all    # its test fails
   git -C $C checkout series/rc26
   bazel test --override_repository=flexptp=$C //patches/flexptp/test:all    # all pass
   ```

   Then on the PR branch alone (one commit on bare upstream): it must pass its own test and fail
   only the other fixes' tests.
2. **The patch stack applies exactly:** regenerated from the series, applied with plain
   `patch -p1` to bare upstream with no offset and no fuzz, the patched tree identical to the
   series, and `git patch-id --stable` matching each series commit to its PR branch.
3. **On the board, before and after** ([§5](#5-proving-a-fix-before-and-after)): the scenario or
   probe that shows the defect, on an image without the fix and the same tree with it.
4. **The matrix** ([§2](#2-full-verification-the-matrix)) on the final images.

Rebuilding after a change to a patch's commit message only must give the same build IDs — that is
the proof the message edit changed nothing that runs.

### 4. A dependency bump

1. Move the pin in `bazel/repositories.bzl` and run `bazel mod deps --lockfile_mode=update` —
   the build runs with `--lockfile_mode=error`, so any change to that file, comments included,
   needs it.
2. `bazel test //...`.
3. Compare the images with the previous pin's. If the build IDs are **identical** the bump
   changed nothing this firmware links — the HAL bump of November 2026 was exactly that — and S8
   on each firmware is enough. Otherwise run the matrix.
4. For flexPTP, also rebase the patch series onto the new pin and check each patch that should
   have merged really did (`git apply -R --check`), as
   [`patches/flexptp/README.md`](../../../../patches/flexptp/README.md#when-a-pull-request-merges)
   describes.

### 5. Proving a fix: before and after

A claim that something is fixed is a measurement, not an argument. The method used for every fix
in this repository:

- **Two images from the same tree**, differing only by the change, each identified by build ID.
- **The same test on both**, chosen to show the defect: a scenario, a check, or a probe written for
  it. It must fail on the first image and pass on the second; a test that passes on both proves
  nothing about the fix.
- **More than one trial** where the defect is timing-dependent — U14 was 0/5 without and 5/5 with.
- **A host test where one is possible**, mutation-tested ([below](#mutation-testing-is-the-entry-fee)),
  so the fix cannot silently regress.
- **Read the board when the console cannot tell you.** A defect that leaves the board alive but
  wrong is often only visible over SWD: U14 was found by reading flexPTP's queues
  (`swd.py ptpq`), the three FreeRTOS wedges by reading the stack, the heap and the console thread.

### 6. Characterisation and soak

The matrix asserts behaviour; it does not characterise accuracy. Two longer measurements exist
for that, and are worth repeating after anything that touches the servo, the timestamp path or
the clock tree:

- **Layer 4 accuracy**: a 15-minute steady-state run per firmware against the hardware-timestamping
  host, RMS and p99 offset — method and results in [l4_performance.md](l4_performance.md).
- **Long floods**: `tools/hil/run.py --elf <elf> --checks dhcp,ptp_flood --flood-seconds 600`,
  and the converged gPTP figure from the `gptp` scenario. Note that the converged gPTP offset
  moves by a factor of four from run to run on the same image; a single run says little.

---

## The layers in detail

### 1. Host unit tests

Pure logic, compiled by the host compiler. The drivers and the NSD logic units live in
`//projects/flexptp_demo_stm32h563/lib`, beside the code they test; the console FIFO and the CLI
tests are in the ThreadX project's `test/` because they link a real kernel.

| Target | Cases | What it pins |
|---|---|---|
| `lib:mac_drv_rx_ring_test` | 13 | Receive descriptor state machine: re-delivery (**F61**), the RBU tail-pointer restart (**F71**), copy-pointer advance (**F58**), and the data/context descriptor pairing rules (**NX-01**) |
| `lib:mac_drv_tx_ring_test` | 12 | Transmit completion ordering, including across the 16-bit counter wrap and half a wrap or a whole one from the last dispatch (**F86**); dropped-vs-sent accounting (**F75**); the per-pass count reset (**F57**) |
| `lib:eth_link_state_test` | 7 | The PHY transition rules (**CX-06**), including the first poll not announcing `DOWN` before auto-negotiation has finished |
| `lib:eth_framer_test` | 9 | The framing decisions lifted out of `drv_send()` (**TS-04**): EtherType mapping, the msw/lsw address split, the saturating chain append |
| `lib:host_harness_test` | 6 | The harness itself — 32-bit arena and function-pointer round-trips. These fail *first* and say why, because if they regress the driver tests corrupt memory rather than failing cleanly |
| `lib:ptp_tx_registry_test` | 14 | **The ABA hazard.** NetX Duo recycles packets, so an entry left behind after consumption would be claimed by a later, unrelated packet at the same address — feeding the servo a real timestamp under the wrong message uid |
| `lib:ptp_ts_codec_test` | 8 | The 12-byte headroom precondition. Below it the three ULONGs were never written, so what is there is payload; returning zeroed-and-false beats a plausible wrong time (the **F59** lesson) |
| `lib:ptp_endpoint_test` | 9 | Five cases of transport × delay mechanism. A wrong destination presents as "no response received", not as a routing bug |
| `lib:ptp_nsd_lifecycle_test` | 14 | **Transactional configuration** (**NX-02**): every socket created is deleted, a failure part-way leaves nothing behind, a failed configure leaves the transport unset |
| `lib:sysmem_bounds_test` | 11 | `_sbrk()`'s window (**NX-03**): the newlib heap bounded at `__RAM_segment_used_end__`, not at the stack, so it cannot grow into the RTOS's memory |
| `flexptp_threadx_netx_demo/test:test_blocking_fifo` | 13 | **F67.** Occupancy is a modular difference of two free-running totals, so a full FIFO reads as full and the arithmetic survives the 2³² wrap |
| `flexptp_threadx_netx_demo/test:test_cli` | 15 | **F74.** A token of exactly `MAX_TOK_LEN` is terminated; a full-length line does not overrun its copy buffer; `ptp servo st` and `ptp servo stm` dispatch to different handlers |
| `lib:mac_drv_ring_fuzz` | 10 inputs | Phase 8's fuzz target, its seeds and its crash file replayed: both rings against the DMA model in any order the hardware allows, checked against a reference -- every frame up once, in order, with its own bytes and timestamp; every transmit timestamp to its callback once, in order (**F86**, its find) |
| `lib:eth_framer_fuzz`, `lib:ptp_ts_codec_fuzz` | 5, 4 inputs | The framer and the codec against references, from their seeds |
| `tools/fuzz:input_test` | 5 | The fuzz input reader's byte order and end of input: what every corpus file means |

`mac_drv.c` needed **no changes at all** to become testable — 97 of its 98 register accesses go
through its `ETH_TypeDef *` parameter — and the register definitions are ST's real ones, so a wrong
bit position cannot make a test lie. How that works, the 32-bit accommodations and the DMA model's
known omissions are in [`test/README.md`](../test/README.md).

### 2. Real kernels on the host

One defect class bit this port three times, always the same shape: **a blocking call from a
context that may not block** — the transmit timestamp from `ETH_IRQHandler`, the heartbeat from
ThreadX's timer thread (**F80**: every heartbeat rejected, no master ever selected), and a comment
that reasoned one was safe because it was not the other. A comment cannot stop the fourth. These
can, because they run the real kernels:

| Target | Kernel | Cases | What it proves |
|---|---|---|---|
| `flexptp_threadx_netx_demo/test:test_rtos_context` | ThreadX `ports/linux/gnu` + ST's CMSIS-RTOS2 wrapper, configured by the firmware's own `tx_user.h` | 7 | From a real `osTimer` callback, `osMessageQueuePut(..., osWaitForever)` **must fail** (−2) and the non-blocking put must succeed — ThreadX's own `txe_queue_send.c`, identical on every port. And the wrapper refuses a blocking call from a context reporting IRQ mode |
| `flexptp_freertos_lwip_demo/test:test_rtos_context` | FreeRTOS POSIX port + the CMSIS-RTOS2 wrapper | 7 | The same questions re-derived for FreeRTOS, where the answers differ: a timer callback is *not* interrupt context and may block; only the ISR half of the rule ports across |
| `patches/flexptp/test:teardown_test` | FreeRTOS POSIX port + flexPTP's FreeRTOS binding, with an "electric fence" heap | 3 | **U11**: a TX timestamp after `unreg_task_ptp()` touches no deleted queue; a stop while the PTP task holds a lock leaves nothing held; stop/start cycles leak nothing |

Be precise about the IRQ half: the host shim's `__get_IPSR()` is settable, so a test can make the
wrapper *believe* it is in an interrupt and assert its guard. Nothing is preempted and there is no
exception frame; it proves the wrapper's guard, not the silicon.

### 3. flexPTP's real engine on the host

`//patches/flexptp/test` builds flexPTP from its own sources — the patched tree the firmware uses
— with a fake hardware port and network-stack driver, mostly in flexPTP's own OS-less mode, where
the engine is synchronous and a test can assert exactly what it did with each message:

| Target | Cases | What it proves |
|---|---|---|
| `rx_validation_test` | 15 | **U12, U13**: ten interference patterns — truncated, wrong-version, foreign and out-of-order messages — each placed before a Sync and between it and its Follow_Up, judged by completed cycles, Syncs accepted and clock steps; three controls. The two slave controls also guard **U1**. **U19**: a master announcing a 16 s interval keeps its slave, and an interval past the table is read inside it |
| `notification_test` | 2 | **U14**: the PTP task starved while heartbeats and a peer's Pdelay_Reqs arrive, then every later Pdelay_Req answered at once, with its own sequenceId |
| `teardown_test` | 3 | **U11**, above |
| `cli_hooks_test` | 2 | **U16**: with `CLI_REG_CMD` and `CLI_REMOVE_CMD` over a command table that behaves like the firmware's, a stop removes exactly flexPTP's commands, sparing the application's either side, and a restart registers each once |
| `byte_order_test` | 3 | **U15**: timestamps round-tripped and checked byte for byte, with nanoseconds either side of 2^23 and a seconds value whose last wire byte has its top bit set. Undefined behaviour that GCC compiles correctly, so only UBSan fails it without the fix |
| `date_print_test` | 5 | **U17**: `tsPrint()`, behind the `time` command, at seventeen dates against `date -u` -- the first and last second of the years in a four-year block, 2025 to 2028, a leap day -- with a canary past its 20-byte buffer |
| `time_arith_test` | 3 | **U20**: the time arithmetic exact in range and wrapping past `int64_t` nanoseconds; under UBSan only, as U15's |
| `clock_id_parse_test` | 3 | **U21**: `hextoclkid()` reads at most a clock identity's sixteen digits |
| `ptp_engine_fuzz` | 9 inputs | Phase 8's fuzz target, its seeds and crash files replayed: the engine fed sessions recorded against the simulated master, and **U19**'s and **U20**'s inputs |
| `ptp_engine_replay_test` | 4 | That the engine target's seeds reach the states they were recorded in, and that no input depends on the one before -- flexPTP keeps its settings across a restart |
| `console_fuzz` | 9 inputs | Phase 8's console target: this project's CLI with flexPTP's commands on it, its seeds and **U21**'s input |
| `console_uut_test` | 4 | That the console target is wired: a typed line reaches flexPTP whatever the receive interrupt's chunk size, and stopping leaves the CLI's table empty (**U16**) |

Each fix's tests fail without it and pass with it, on the patch stack and on each PR branch alone
(U15's under UBSan);
the override recipe is in [`patches/flexptp/README.md`](../../../../patches/flexptp/README.md#host-tests).

### 4. Checks on the linked image

| Target | Asserts |
|---|---|
| `tools/ci:cxx_rules_test`, `cxx_rules_freertos_test` | the linked image contains no `operator new`/`delete`, no `__cxa_throw`, no RTTI (finding CX-07) — checked against the image, not the sources |
| `tools/ci:seeding_test` | every file both projects have is either identical or explicitly per-project, so a fix cannot exist in one firmware and be silently missing from the other |
| `tools/stack:threadx_test`, `freertos_test` | the static stack bound of every thread and of the main stack, over the linked image, against its size with a 10% margin (phase 7 of [static_analysis_plan.md](../../../../docs/static_analysis_plan.md)); CI runs them on `dbg` and `opt` as well |

The build itself is a check too: first-party code compiles with `-Wall -Wextra -Werror`, against a
compiler pinned by sha256, so a warning fails the build rather than a log scan (decision D13).

### 5. Tool tests

`tools/hil:scenarios_test` (15) pins the parsers that decide PASS or FAIL on the board — a
`ptp info` reply cut off mid-line once read `00a0c9` as a clock identity, and `cpp_ctor` once
passed on the first word of `DID NOT RUN` — and the malformed-PTP packet builders. `tools/hil:swd_test` (15) drives the SWD readers over synthetic target memory laid
out by hand, including every corruption actually found: a stack overflowed into its own heap header,
a looping free list, a stacked PC of `0xfffffe00` with T clear, and flexPTP's queues as the stuck
ThreadX board had them. `tools/hil:find_openocd_test` (10) pins that the harness uses `$OPENOCD` or Bazel's OpenOCD, built
before it is used, and never a stale copy; and
`tools/flash:openocd_capability_test` asserts the selected OpenOCD is ST's fork with the
`stm32h5x` driver — a build that "succeeded" does not imply a usable flasher.
`tools/ci:warning_scope_test` and `tools/ci:vendored_warnings_test` pin the two warning tools'
own logic: which compiles must be under the warnings, and that a re-run vendored compile has
really lost its `-w` — either one wrong would report clean code that is not.

### 6. HIL checks

`tools/hil/run.py` drives the board's serial CLI over pyserial, with OpenOCD for flash and reset.
Fourteen named checks; S8 runs all of them, in this order:

| Check | Asserts |
|---|---|
| `build_id` | **the board is running the image this run was given** |
| `boot` | PHY identified, link up |
| `cli` | command table populated (26 of 64 slots on both firmwares) |
| `osinfo` | kernel version and free memory |
| `cpp_ctor` | static C++ constructors ran before `main` |
| `threads` | the documented thread set and **every** priority (**TS-05**); ThreadX only |
| `irq_prio` | exception and interrupt priorities match the documented table, per firmware (**NX-04**) |
| `ptp_start` | addend programmed to the computed nominal |
| `dhcp` | address acquired |
| `ping` | round trip from the host, loss and latency |
| `ptp_ts` | T2 and T3 both advancing — before `ptp_sync`, because a servo missing T3 can still look converged |
| `ptp_sync` | `SLAVE`, settled for 60 s, offset sampled over 30 Syncs |
| `counters` | every drop and refusal counter zero, read from `ethstat`'s `key=value` lines (**GI-02**) |
| `ptp_flood` | 120 s saturation flood (~76 000 pps): afterwards the CLI answers, ping is clean, PTP is back in SLAVE; `ptp.drop_txts` ≤ 16 (**U5**) |

`--firmware freertos` selects the per-firmware expectations — the interrupt table differs because
the two kernels require different things of SysTick and SVCall. The earlier stages (S0, S1, S3–S7)
are the subsets that were meaningful at each stage of the ThreadX port; S0 is the quick bench check.
`--compare tools/hil/baseline.json` diffs against values captured from the pre-port firmware.

### 7. HIL scenarios

`tools/hil/scenario.py` runs the long tests, each minutes long, driving the host's ptp4l units,
flooding the link or speaking PTP at the board. Presets:

| Preset | Scenarios | What it covers |
|---|---|---|
| `fixes` | `u1` `u2` `u3` `u4` `pup` `gptp` `smss` `stopstart` `stopstart_busy` `master_delresp` | one regression test per upstream finding, gPTP convergence, SLAVE → MASTER → SLAVE, stop/start |
| `load` | `gptp_flood` `master_flood` `stopstart_flood` `cli_flood` `cli_load` `stopstart_load` `console_flood` | saturation and 20 kpps floods as slave, as master, during stop/start, with CLI traffic, and silent |
| `robust` | `fuzz` | nine classes of malformed and foreign PTP traffic (**U12**, **U13**) |
| `finish` | `stacks` `health` | stack headroom over SWD after the deepest commands; the end-of-run gate |
| `all` | all of the above | |

With `--elf`, a scenario run refuses to start on a build-ID mismatch, and the SWD parts run: the
console thread after `console_flood`, every stack in `stacks`, the heap walk and fault decode in
`health`, and flexPTP's queues after `gptp_flood` and `master_flood` (**U14**). The full table, the
fuzz classes and the reasoning are in [`tools/hil/README.md`](../../../../tools/hil/README.md#scenarios-the-long-tests).

### 8. SWD inspection

`tools/hil/swd.py --elf <elf> {snapshot,heap,stacks,fault,console,ptpq,all}` reads the target from
symbols alone — it needs no debug info, so it works on a release image — in one short halt per
operation, and always resumes the core. It is the tool for a board that is alive but wrong, or dead:
what to run for each symptom is in
[`tools/hil/README.md`](../../../../tools/hil/README.md#reading-a-wedged-board).

---

## Reading results

| Runner | Exit status |
|---|---|
| `run.py` | `0` all passed · `1` something failed or regressed · `2` board unreachable · `3` passed but incomplete |
| `scenario.py` | `0` no assertion failed · non-zero otherwise, including a build-ID refusal |
| `matrix.sh` | `0` every step passed · `1` otherwise |

**A `SKIP` is not a pass.** "We could not test it" and "it works" are different claims, and
conflating them is how F42 survived for days. With no `--elf` and no `--flash`, `build_id` SKIPs
and the run is incomplete: no claim was made about which image was tested, so none is checked.

Bench faults that look like firmware faults, all seen here:

| Looks like | Was |
|---|---|
| `ptp_sync` or `health` finds no Sync samples just after a flash | the board had not had time to select a master and settle; S8 waits for that, a bare `health` does not |
| the board elects itself master (`56001e…`) in the default profile | the host is running the **gPTP** ptp4l unit, left by an interrupted script: `systemctl start flexptp-ptp4l-default` |
| Sync arrives, Delay_Resp never does | a switch in the path — use the direct cable (F42) |
| a frozen tick, no ping, no console | the core left halted by an SWD script that died between `halt` and `resume`; `swd.py` always resumes, ad-hoc OpenOCD sessions may not |

---

## What is reachable, measured

Derived against this repository's own finding log rather than estimated. Of the ~23 findings in
[port_review.md](port_review.md) that fall in code the ThreadX port wrote or rewrote:

| Reach | Share | Example findings |
|---|---|---|
| Catchable by a host test | ~50% | F57, F61, F58, F75, F54, F69, F67, F74, F59 |
| Regression-lockable, but discovery needed hardware | ~25% | F71, F76, F52, F68, F72, F73 |
| Irreducibly hardware | ~25% | F70, F62, F51, F53, F42, and the clock-tree findings |

The full working is in [threadx_porting_plan.md](threadx_porting_plan.md) under *How far mocks
actually reach*. The findings since bear it out: of the November 2026 set, U12–U14 became
host-testable once found, while the three FreeRTOS wedges — a CLI stack overflow under preemption,
a stale `pbuf->tx_cb` called from the ETH ISR, a console thread one completion flag ahead — and
U14's discovery all needed a flooded board.

> **The asymmetry matters more than the ratio.** Mocks are excellent at *preventing recurrence*
> and poor at *first discovery*. F71 is the clearest case: the RX ring's RBU latch needs a
> tail-pointer write to restart, and a model would only reproduce that if its author already
> knew. The model would have been wrong in exactly the way the code was wrong, and the suite
> would have been green.

---

## Mutation testing is the entry fee

A characterisation test that cannot fail is worse than no test — it costs the same to maintain
and buys a false sense of coverage. Every finding pinned by a host test was mutation-tested: the
defect reintroduced, the suite re-run, the source restored and verified byte-identical. For the
flexPTP fixes the mutation is the fix's absence, and the override recipe above runs it.

| Mutation | Result |
|---|---|
| Drop `!(bd)->ext.inFlight` from `ETHHW_DESC_NEEDS_PROCESSING` (**F61**) | `RxRing.DoesNotRedeliverAFrameStillInFlight` fails |
| Drop the in-flight markers `ETHHW_ProcessRx()` sets (**F61**) | `lib:mac_drv_ring_fuzz` fails on its seeds alone: a frame comes up twice |
| Drop the deferral of a frame whose context descriptor the DMA still owns (**NX-01**) | `lib:mac_drv_ring_fuzz` fails on its seeds alone: a frame comes up before its timestamp is written |
| Order the waiting transmit timestamps by an `int16_t` distance from `txCntAcked` again (**F86**) | both `TxRing.F86_*` tests fail -- dispatched 1, 2, 0 and 2, 1 -- and `lib:mac_drv_ring_fuzz` on its crash file; `DispatchesInOrderAcrossTheSixteenBitCounterWrap` passes either way |
| Remove the `DMACRDTPR` write from `ETHHW_RestoreRXDesc` (**F71**) | `RxRing.RestoringWritesTheTailPointerToRestartTheEngine` fails |
| Hoist `found` out of `ETHHW_ProcessTx`'s retry loop (**F57**) | six `TxRing` tests **time out** |
| Widen the ordering delta to `int32_t` | `TxRing.DispatchesInOrderAcrossTheSixteenBitCounterWrap` fails |
| `ptp_tx_registry_take()` reads instead of clearing | 5 tests fail |
| `ptp_tx_registry_cancel()` does nothing | 1 test fails |
| Drop the codec's headroom precondition | 1 test fails |
| Remove the registry's stale-entry eviction (**AR-02**) | 1 test fails |
| Announce `DOWN` on the first PHY poll (**CX-06**) | 1 `LinkState` test fails |
| Publish the link to the stack only on `UP` | 2 `LinkState` tests fail |
| Evict at `MAX_AGE` 1 instead of 16 | 3 tests fail — the bound has to be wrong in *both* directions to be worth having |
| Swap the msw/lsw halves of the destination MAC (**TS-04**) | 1 `EthFramer` test fails |
| Off-by-one in the saturating chain append | 2 `EthFramer` tests fail |
| Transpose the ARP and RARP EtherTypes | 1 `EthFramer` test fails |
| Derive FIFO occupancy from the two indices (**F67/N1**) | 4 `Fifo` tests fail — one of them by *timing out*, because a full FIFO reporting empty stalls the blocking push |
| `strncpy` without the terminator (**F74/N12**) | 1 `Cli` test fails |
| Shrink the CLI line-copy buffer by one (**F74/N8**) | 1 `Cli` test fails |
| Match commands on a prefix rather than the whole token | 1 `Cli` test fails |
| Endpoint teardown stops zeroing | 1 test fails |
| Widen the RFC 1112 mask from 23 to 24 bits | 1 test fails — *but only after the test was fixed* |
| Assert the timer-thread blocking put SUCCEEDS (**F80** inverted) | `RtosContext.BlockingEnqueueFromATimerCallbackIsRejected` fails, reporting −2 vs 0 |
| Drop the context descriptor's `OWN` check (**NX-01**) | 2 `RxRing` tests fail — a frame is delivered stamped `1 080 035 208 ns`, the buffer address |
| Drop the stray-context-descriptor skip (**NX-01**) | `RxRing.DoesNotMistakeAStrayContextDescriptorForAFrame` fails |
| Drop the `CTXT` test on the context slot (**NX-01**) | `RxRing.DoesNotReadTheNextFrameAsATimestamp` fails — **and this test exists only because that mutation survived the first round** |
| Test the context slot for ownership alone, not for in flight (**F82**) | `RxRing.WaitsForAContextSlotTheReceiveThreadStillHolds` fails: the frame goes up while its context slot still holds another |
| Drop the interrupt mask from `ETHHW_RestoreRXDesc` (**F83**) | `RxRing.HoldsInterruptsOffWhileItRestoresADescriptor` fails: interrupts enabled in the middle of the handoff |
| Bound nothing in `ETHHW_ProcessRx`'s backward scan (**F81**) | `RxRing.DrainsAFullRingAndReturns` fails, by its alarm, on a full ring |
| Remove `patches/cmsis_rtos_threadx/0001` | `MessageQueue.AOneByteMessageTouchesNothingButItsByte` fails on the guard bytes; under `--config=asan`, a heap-buffer-overflow |
| Drop `lib/runtime/assert.c` (**F84**) | `//tools/stack:threadx_test` and `:freertos_test` fail: the CLI's bound comes back at 2 732 and 2 720 B against its 2 560, through newlib's assert and `__sbprintf()`, whose stdio calls through pointers the tables do not resolve |
| Mark the sockets created only once the whole sequence succeeded (**NX-02**) | 3 `Lifecycle` tests fail, reporting a socket the stack still holds |
| Leave the transport set across a teardown (**NX-02**) | 4 `Lifecycle` tests fail |
| Remove `0011` (**U11**) | both `Teardown.U11_*` tests fail: a SIGSEGV on the deleted `sTxCbFIFO`, a console mutex left held |
| Remove `0012` (**U12**) | the five `Engine.U12_*` tests fail |
| Remove `0013` (**U13**) | the five `Engine.U13_*` tests fail |
| Remove `0014` (**U14**) | `Peer.U14_AfterABurstEveryPdelayReqIsStillAnswered` fails: 0/10 answered on time |
| Remove `0016` (**U16**) | both `CliHooks.U16_*` fail: a stop leaves 8 commands for 2, an earlier application command among the removed; a restart makes 27 for 20 |
| Remove `0017` (**U17**) | two `DatePrint` tests fail: six of seventeen dates, the first second of 1971–1973 and 2025, 2027, 2028, print as the year before with day 366 or 367 and a month off the stack |
| Remove `0018` (**U18**) | on the host, nothing: `byte_order_test` pins the value and passes either way, because the host's layout leaves the char array aligned. On the board, the checked image halts in `FLEXPTP_ntohll()` at the first PTP message, a UBSan trap |
| Remove `0019` (**U19**) | the two `Engine.U19_*` tests fail: with a master whose Announces give 16 s the slave completes 0 cycles of 10, at an interval of 5 one of 5. Under `--config=asan`, UBSan reports the index (`format_utils.c:16`), and `ptp_engine_fuzz`'s replay of the fuzzer's input fails too |
| Remove `0020` (**U20**) | under `--config=asan`, `time_arith_test`'s two `U20_*` tests fail at their first timestamp (`timeutils.c:54`, signed overflow), and `ptp_engine_fuzz`'s replay of the fuzzer's input; in a plain build nothing does, because GCC wraps |
| Remove `0021` (**U21**) | `ClockIdParse.U21_DigitsPastTheSixteenthAreIgnored` fails, in a plain build too: x86 shifts modulo 64, so the seventeenth digit lands in the first byte. Under `--config=asan` UBSan reports the shift (`clock_utils.c:53`), and `console_fuzz`'s replay of the fuzzer's input fails |
| Remove `0015` (**U15**) | under `--features=ubsan`, `byte_order_test`, `notification_test` and `rx_validation_test` fail at their first timestamp (`msg_utils.c:214` writing, `:246` reading); in a plain build nothing does, because GCC compiles the undefined shifts to the right bytes |
| Remove `0001` (**U1**) | the two slave controls in `rx_validation_test` fail: the BMCA records a byte-reversed grandmaster |

Do the same for any new test: break the thing, watch it go red, put it back.

What this exercise taught, each lesson of which changed the code:

- **F57 presents as a hang, not a wrong value.** With the per-pass count hoisted, `found` never
  reaches zero and the drain loop spins forever. A test without a timeout wedges the suite instead
  of failing it — which is what Bazel's test `size` and its timeout are for.
- **A third NX-01 branch survived the first mutation round.** Checking that the context slot is
  application-owned is not sufficient, because an ordinary frame in that slot is
  application-owned too — so `if (1)` in place of the `CTXT` test passed the whole suite. The
  discriminating case needs a TSA frame with a *normal* frame behind it.
- **The first wrap-ordering test could not fail.** Four timestamped frames straddling the wrap are
  ordered identically by correct modular arithmetic and by the buggy widened subtraction. A
  discriminating case needs two candidates pending *simultaneously* on opposite sides of the wrap,
  which is why that test sends untimestamped filler frames to open a gap.
- **One test was vacuous.** The RFC 1112 mask check originally asserted against 224.0.1.129, whose
  third octet is `0x00` — so it passed whether the mask was `0x7F` or `0xFF`. It now uses
  239.129.1.1, whose third octet puts the bit in play.
- **A host test that depends on leftover state is not a test.** The first `rx_validation_test`
  results changed with test order: `reg_task_ptp()` queues a reset that a later test then
  processed. Each fixture now processes it in `SetUp()`, and asserts the core really was reset.

---

## What CI gates

`.github/workflows/ci.yml`, on every push and pull request:

| Job | Asserts |
|---|---|
| **Build** (both firmwares × `dbg`, `opt`) | all four images compile and link, with **zero first-party warnings** (`-Werror`); the C++ rules and the static stack bounds on each image; then GCC's `-fanalyzer` over each image's first-party code, also as errors (`--features=analyze`); and in `dbg`, the checked image (`--config=checked`: UBSan in trap mode and the stack protector) builds and is uploaded for the bench |
| **Tests** | `bazel test //...`: layers 1–5, including building ST's OpenOCD from source — a clean clone can flash; then `tools/ci/check_warning_scope.py`: every first-party compile, board and host, is under its warnings and none carries `-w` |
| **Sanitizers** | the C/C++ tests and the fuzz targets' corpus replays again under AddressSanitizer, LeakSanitizer and UBSan (`--config=asan`), each fatal on its first report |
| **MemorySanitizer** | the C/C++ tests and the fuzz replays again under MSan (`tools/sanitizers/msan.sh`, `--config=msan`), compiled by clang with an instrumented libc++: an uninitialised value that decides a branch, an address or a system call fails the test, with where it was created |
| **Lint** | `tools/lint/lint.sh`: clang-tidy and cppcheck over every first-party library the two firmwares link, as the board builds them, then over the host's build of all first-party code, tests included -- each target with its own include paths and defines. The Clang Static Analyzer, the `bugprone`, `cert`, `misc`, `portability` and `performance` checks, and cppcheck's `warning` and `portability`, with the HAL and kernels' headers in view; every finding an error |
| **Docs cross-references** | every relative link and in-document anchor in the Markdown resolves |

And `.github/workflows/fuzz.yml`, nightly and on demand rather than on push: every fuzz target for
five minutes, under libFuzzer with ASan and UBSan, from the corpus the last run left. A failure
there is a finding, not a broken push -- a fuzzer can find an old bug on a commit that did not
cause it -- and the input that reproduces it is uploaded ([`tools/fuzz`](../../../../tools/fuzz/README.md)).

**The board is not in CI.** Layers 6–8 are run by hand, by the procedures above, and their results
are recorded with build IDs in [`docs/flexptp_upstream_review.md`](../../../../docs/flexptp_upstream_review.md)
and in the [latest run](#latest-full-verification) below.

---

## Known gaps

Stated plainly, because a gap that is written down is a decision and a gap that is not is an
accident.

- **Codegen defects are invisible to the host layers.** F70 and F62 are properties of the
  optimised ARM build. The host tests compile different code, with a different compiler, for a
  different instruction set. A green host run is *no evidence* about either — which is why the
  release image is verified on the board every time.
- **Memory ordering is not modelled.** `__DSB`/`__DMB` are no-ops in the host shim.
- **`-fanalyzer` gates on the board's build, and only reports on the host's.** On the ARM build
  (`--features=analyze`, the last step of each Build job) it covers every first-party file of
  both images, as errors: the compiler is pinned, so a new diagnostic arrives only with a
  toolchain bump. Less `-Wanalyzer-infinite-loop`, which would report every deliberate halt. On
  the host it compiles the first-party units — the NSD units, the framer and link-state rules,
  the driver through `host_mac_drv`, the Ethernet model, the FIFO and the CLI — as warnings,
  because that compiler is the distro's, and not the GoogleTest files, which take minutes each
  and spend them in gtest; Bazel prints such a warning only from the compile that produces it.
  What each build finds depends on the optimisation level: a dereference inside
  `if (p == NULL)` is reported at `-O2` and not at `-O0`. One blind spot, measured on GCC 15.2:
  a NULL dereference is reported at offset 0 only — `p->first` is caught, `p->later` is not,
  even unconditionally.
- **The lint does not see vendored code**, by design: the in-tree targets that compile flexPTP's,
  lwIP's or ARM's sources are tagged `no-lint`, as they are `-w`. `tools/ci/vendored_warnings.py`
  is the one look under that.
- **On the host, the lint skips what GoogleTest's idioms trip**: static registration
  (`cert-err58-cpp`), fixtures' public members and `optional<>`s emplaced in `SetUp()`, and
  const-correctness. The board's build has all of them on.
- **FreeRTOS's `threads` check is a permanent SKIP.** Its `osinfo` does not enumerate tasks, so the
  documented FreeRTOS task priorities are not asserted on the board.
- **All three receive drop counters are instrumented and none has ever fired** under ordinary
  load: 53 000 UDP frames at line rate, and again with the pool cut from 8 to 2; 70 600 frames of
  1 400 B in 8 s, 0 dropped. A counter that has never incremented is a counter whose increment has
  never been tested.
- **The `ETHHW_Init()` GPIO/RCC/NVIC preamble has no seam.** It is the one unparameterised block
  in `mac_drv.c`; the descriptor state machine was the part with the finding history.
- **The real network stack never runs on the host.** Real NetX Duo over a RAM driver was planned
  as S5e option A and deliberately skipped — see [threadx_s5e_plan.md](threadx_s5e_plan.md). The
  board layers cover it instead.
- **The CLI is starved during a saturation flood**, on both firmwares and on every image measured,
  and on FreeRTOS + lwIP down to 20 kpps. Recorded as OBSERVED, not asserted; what is asserted is
  that it comes back.
- **Timing, preemption and races stay on the bench**, as does everything downstream of the
  timestamp capture itself — the PHY, the clock tree and the wire.

---

## Latest full verification

**2026-12-01, phase 8** of [`docs/static_analysis_plan.md`](../../../../docs/static_analysis_plan.md):
tree `6f4378b`, with the three fixes the fuzzers found in flexPTP (U19-U21, sixteen patches in all)
and F86 in the driver. S8 through `tools/hil/matrix.sh` on all six images, the checked ones
included; then the board left on release ThreadX, S0 9/9. Host: `bazel test //...` 49/49, and the
C/C++ tests with the fuzz replays 36/36 under each of `--config=asan` and MSan.

| Image | Build ID | Text | S8 |
|---|---|---|---|
| release ThreadX | `37e9f22f` | 135 580 B | 14/14 |
| release FreeRTOS | `05fe636b` | 149 292 B | 13/14, `threads` SKIP |
| debug ThreadX | `3a3531eb` | 145 620 B | 14/14 |
| debug FreeRTOS | `5a7830da` | 151 716 B | 13/14, `threads` SKIP |
| checked ThreadX | `c39351ab` | 212 844 B | 14/14 |
| checked FreeRTOS | `82f79367` | 210 380 B | 13/14, `threads` SKIP |

The release images' text is the size phase 7's was, to the byte, by coincidence of what grew and
what shrank: the disassembly of the release ThreadX image shows `ptp_logi2ms()`'s clamp and its
24-byte table, and the build IDs differ.

**2026-11-29, the compiler bump to Arm GNU Toolchain 15.3.rel2** (phase 9 of
[`docs/static_analysis_plan.md`](../../../../docs/static_analysis_plan.md)), tree `2960011` with
`CLI_REMOVE_CMD` defined and all twelve flexPTP patches. Every object is identical to rel1's but for
`.comment`, and each image differs from rel1's only in `.comment` and its build ID, so this is S8
through `tools/hil/matrix.sh`, not the scenario campaign; that is the 2026-11-27 entry below. Host
suites: 30/30 in fastbuild, `dbg` and `opt`.

| Image | Build ID | Text | S8 |
|---|---|---|---|
| release ThreadX | `90c53925` | 144 260 B | 14/14 |
| release FreeRTOS | `6eef0f44` | 158 300 B | 13/14, `threads` SKIP |
| debug ThreadX | `34a93ddf` | 154 316 B | 14/14 |
| debug FreeRTOS | `06f7afda` | 160 732 B | 13/14, `threads` SKIP |

Earlier the same day, on rel1 with `CLI_REMOVE_CMD` just defined: `stopstart` and `stopstart_busy`
37/37 on each release image, and `stacks` with the CLI thread keeping 868 B (ThreadX) and 920 B
(FreeRTOS) untouched.

**2026-11-27**, tree `b742e43` with the `DEBUG` fix to `toolchain/BUILD.bazel`, all nine flexPTP
patches, every dependency at upstream head. Host suites: 24/24 targets in fastbuild, `dbg` and
`opt`. On the board:

| Image | Build ID | Text | S8 | Scenarios |
|---|---|---|---|---|
| release ThreadX | `1363dd8b` | 148 640 B | 14/14 | 18, **105/105** (51 min) |
| release FreeRTOS | `208f134e` | 162 656 B | 13/14, `threads` SKIP | 20, **113/113** (58 min) |
| debug ThreadX | `0f906149` | 221 840 B | 14/14 | 18, **105/105** (51 min) |
| debug FreeRTOS | `d0e1f0e3` | 224 432 B | 13/14, `threads` SKIP | 20, **113/113** (58 min) |

Every SWD check passed on all four: flexPTP's queues in step after both flood scenarios, the
console thread in step, every stack with at least 256 B untouched, and the FreeRTOS heap
consistent. Earlier campaigns, and the before/after evidence for each fix, are in
[`docs/flexptp_upstream_review.md`](../../../../docs/flexptp_upstream_review.md).
