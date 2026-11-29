# aspect_rules_lint patches

One patch to `aspect_rules_lint` 2.9.1, applied through `single_version_override` in
`MODULE.bazel` (after BCR's own two). Phase 5 of
[`docs/static_analysis_plan.md`](../../docs/static_analysis_plan.md).

| File | Change | Why |
|---|---|---|
| `lint/cppcheck.bzl` | Pass each target's defines, as `-D`, beside its include paths | The aspect passed include paths only. Without defines cppcheck checks every `#ifdef` configuration it finds; with any `-D` given it checks only that one. Neither is the build. The target's own `defines` -- `ETH_NETXDUO` for one firmware, `ETH_LWIP` for the other -- now reach it, as the clang-tidy aspect beside it already passes them. |
| `lint/clang_tidy.bzl` | Drop `-fanalyzer` from the flags handed to clang | The host targets compile with GCC's `-fanalyzer` (phase 2), which clang rejects as an unknown argument, so every one of them failed to lint. The aspect already drops other GCC-only flags (`-fstack-usage`, `-fno-canonical-system-headers`); this joins them. |

Both are small and general, and worth offering upstream; the clang-tidy one is drafted, against
rules_lint's `main`, in [`tools/upstream/rules_lint/`](../../tools/upstream/README.md#the-bazel-module-fixes).
Until they land, this stays; on a
version bump, regenerate it against the new files and check that cppcheck's configuration line
(`Checking <file>: <defines>...`) still lists the target's defines.
