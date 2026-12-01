#!/usr/bin/env bash
# MemorySanitizer over every C/C++ test: --config=msan in .bazelrc, phase 6 of
# docs/static_analysis_plan.md.
#
#   tools/sanitizers/msan.sh [extra bazel test flags]
#
# The C/C++ tests, and the fuzz targets' corpus replays (rules_fuzzing's, which are not cc_test),
# rather than //..., as for --config=asan: //tools/flash:openocd_capability_test
# would otherwise rebuild an MSan OpenOCD, for nothing. And MSan is pointed at llvm-symbolizer
# from the same LLVM, so that a report names functions and lines rather than offsets: the
# symbolizer is in the output base, whose path .bazelrc cannot know.
#
# The first run builds the toolchain's runtimes from source -- libc++, compiler-rt and glibc's
# link stubs, with MSan and without -- several minutes; after that they are cached like any
# other action.
set -euo pipefail
cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/../.."

# Each on its own line, so a failed query fails the script, with Bazel's error on stderr.
tests=$(bazel query 'kind(cc_test, //...) + attr(tags, "\bfuzz-test\b", tests(//...))')
[[ -n "$tests" ]] || { echo "no tests to run" >&2; exit 1; }
symbolizer=$(bazel cquery --output=files @llvm//tools:llvm-symbolizer)
output_base=$(bazel info output_base 2>/dev/null)
[[ -x "$output_base/$symbolizer" ]] || { echo "no llvm-symbolizer at $output_base/$symbolizer" >&2; exit 1; }

# Origins, so that a report says where the value was created, and line tables, so that it gives
# file and line: --config=msan sets neither, and fastbuild links with -Wl,-S, which would strip the
# tables again. Both also reach the runtimes the toolchain builds, libc++ among them. Here and not
# in .bazelrc, because a --copt there would reach the ARM compiler too, which knows neither;
# nothing this script builds is for the board.
# shellcheck disable=SC2086 # one label per word
bazel test --config=msan --copt=-fsanitize-memory-track-origins --copt=-gline-tables-only --strip=never \
    --test_env=MSAN_SYMBOLIZER_PATH="$output_base/$symbolizer" "$@" $tests
