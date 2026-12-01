# Fuzzing

Coverage-guided fuzzing of the code that reads input from outside: phase 8 of
[the static analysis plan](../../docs/static_analysis_plan.md#phase-8--fuzzing-the-parsers-optional).
The fuzzer is libFuzzer, with ASan and UBSan, from hermetic-llvm, the toolchain the MemorySanitizer
job uses; the rules are [`rules_fuzzing`](https://github.com/bazel-contrib/rules_fuzzing)'s,
from BCR (decision 18).

## The targets

| Target | What it feeds | Checked against |
|---|---|---|
| `//patches/flexptp/test:ptp_engine_fuzz` | flexPTP's real engine, as patched: any sequence of datagrams on either transport, receive times, heartbeats and setting changes, from seeds recorded against a simulated master | a bound on what the engine transmits per step; and `ptp_engine_replay_test`, that every seed replays its session and none depends on what ran before it |
| `//patches/flexptp/test:console_fuzz` | the console as the firmware has it: `lib/cli/cli.c`'s line editor, history and tokenizer, with flexPTP's commands registered on it, typed a few bytes per receive interrupt -- escapes, backspaces, over-long lines and tokens, and every `ptp` command's arguments | that stopping flexPTP leaves the CLI's table empty (U16); and `console_uut_test`, that a typed line reaches flexPTP's handler, so the fuzzer cannot run clean on input that never does |
| `//projects/flexptp_demo_stm32h563/lib:mac_drv_ring_fuzz` | `mac_drv.c` against the Ethernet DMA model: frames with and without timestamps, timestamps written late, stray context descriptors, transmits and their completions, the receive thread holding and returning frames, interrupts masked and unmasked, and DMA writes inside the driver's own barriers | a reference of both rings: every frame up once, in order, with its own bytes and timestamp, and the whole ring the DMA's again at the end; every transmit copied whole, refused only when the ring is full, and every requested timestamp to its callback once, in order |
| `//projects/flexptp_demo_stm32h563/lib:eth_framer_fuzz` | addresses and packet chains to the NetX Duo driver's framing | a reference header writer and a model of the buffer, byte for byte |
| `//projects/flexptp_demo_stm32h563/lib:ptp_ts_codec_fuzz` | packet buffers of any headroom and alignment to the timestamp read | its contract: refuse under 12 bytes, otherwise the two words as stored |

Every target is three things, all from `fuzz_test()` in [`defs.bzl`](defs.bzl):

- **`<target>`, a test** that replays the committed corpus, `fuzz/<target>/` beside the code:
  `seeds/`, which a program writes, and `crashes/`, the input of each crash since fixed. It runs in
  `bazel test //...` (GCC), under `--config=asan` (GCC's ASan and UBSan) and under MSan, so the
  corpus is a gate in three CI jobs. Without `--config=fuzz` it is built with `rules_fuzzing`'s
  replay engine rather than libFuzzer.
- **`<target>_harness`**, the `LLVMFuzzerTestOneInput`, an ordinary library so that the lint and
  the warning gates reach it.
- **`<target>_seeds`**, the seed generator, and **`<target>_seeds_test`**, which fails if the
  committed seeds are no longer exactly what it writes. After changing a harness's input format:

  ```bash
  bazel run //projects/flexptp_demo_stm32h563/lib:eth_framer_fuzz_seeds
  ```

## Running the fuzzers

```bash
tools/fuzz/fuzz.sh 300
```

builds every target with `--config=fuzz` and fuzzes each for 300 seconds (60 by default; name
labels after the time to run only those). The first build compiles libFuzzer and the sanitizer
runtimes from LLVM's source, about 8 minutes; after that they are cached. Each target keeps
what it finds in `$FUZZ_OUT/<target>/` (default `~/.cache/flexptp-fuzz`): `corpus/`, which the
next run starts from, and `artifacts/`, a `crash-*`, `leak-*`, `timeout-*` or `oom-*` file for
each failure. The script fails if any target failed, and lists the files.

To reproduce one, run the instrumented binary on that file alone (an absolute path: `bazel run`
does not run in the source tree), which executes it once and prints the report again:

```bash
bazel run --config=fuzz //projects/flexptp_demo_stm32h563/lib:eth_framer_fuzz_bin -- /path/to/crash-...
```

Once it is fixed, copy the file into the target's `fuzz/<target>/crashes/` with a name that says
what it was, so the replay test keeps it fixed.

UBSan's reports stop the run (`fuzz_support.c`): hermetic-llvm compiles UBSan recoverable, and a
fuzzer that only printed them would keep the input as an ordinary corpus entry.

## In CI

The corpus replay is part of the Tests, Sanitizers and MemorySanitizer jobs in `ci.yml`. The
fuzzing itself is `fuzz.yml`: nightly and on demand, a time box per target, the corpora kept
between runs in the Actions cache, and the artifacts uploaded when a target fails. It does not
gate a push (decision 20): a fuzzer can find an old bug on a commit that did not cause it.

## Writing a harness

- Read the input through `fuzz::Input` ([`fuzz_input.h`](fuzz_input.h)), not libFuzzer's
  `FuzzedDataProvider`, which GCC's replay build does not have. Its reads are big-endian and
  zero past the end.
- Check more than the absence of a crash: compare against a reference, or assert an invariant
  the code promises. A harness that only calls the code finds only what the sanitizers see.
- Reset every piece of state the code under test keeps, at the start of each input: libFuzzer
  runs millions of inputs in one process, and a crash that needs the previous input's state
  cannot be reproduced from one file.
- Seeds go through the generator, in C++, with the same helpers the unit tests use.
