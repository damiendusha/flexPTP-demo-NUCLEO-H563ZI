# aspect_rules_lint patches

One patch to `aspect_rules_lint` 2.9.1, applied through `single_version_override` in
`MODULE.bazel` (after BCR's own two). Phase 5 of
[`docs/static_analysis_plan.md`](../../docs/static_analysis_plan.md).

| File | Change | Why |
|---|---|---|
| `lint/cppcheck.bzl` | Pass each target's defines, as `-D`, beside its include paths | The aspect passed include paths only. Without defines cppcheck checks every `#ifdef` configuration it finds; with any `-D` given it checks only that one. Neither is the build. The target's own `defines` -- `ETH_NETXDUO` for one firmware, `ETH_LWIP` for the other -- now reach it, as the clang-tidy aspect beside it already passes them. |
| `lint/clang_tidy.bzl` | Drop `-fanalyzer` from the flags handed to clang | The host targets compile with GCC's `-fanalyzer` (phase 2), which clang rejects as an unknown argument, so every one of them failed to lint. The aspect already drops other GCC-only flags (`-fstack-usage`, `-fno-canonical-system-headers`); this joins them. |

The defines reach cppcheck from the context the aspect builds by merging the target's with its
`implementation_deps`'. The merge keeps `defines` and drops `local_defines`, so a target's
`local_defines` never reach cppcheck. No first-party target has any, so this patch does not take
them; the upstream draft does.

Both are small and general, and worth offering upstream; both are drafted, in
[`tools/upstream/rules_lint/`](../../tools/upstream/README.md#the-bazel-module-fixes). Until they
land, this stays; on a version bump, regenerate it against the new files and check that cppcheck's
configuration line (`Checking <file>: <defines>...`) still lists the target's defines.
