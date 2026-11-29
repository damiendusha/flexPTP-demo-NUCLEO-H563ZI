#!/usr/bin/env bash
# MemorySanitizer over every C/C++ test: --config=msan in .bazelrc, phase 6 of
# docs/static_analysis_plan.md.
#
#   tools/sanitizers/msan.sh [extra bazel test flags]
#
# The C/C++ tests rather than //..., as for --config=asan: //tools/flash:openocd_capability_test
# would otherwise rebuild an MSan OpenOCD, for nothing. And MSan is pointed at llvm-symbolizer
# from the same LLVM, so that a report names functions and lines rather than offsets: the
# symbolizer is in the output base, whose path .bazelrc cannot know.
#
# The first run fetches the toolchain and builds the instrumented libc++, about a minute, which
# needs cmake and ninja; //bazel:llvm_msan.bzl.
set -euo pipefail
cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/../.."

# Each on its own line, so a failed query fails the script -- with Bazel's error on stderr: the
# cquery is what first fetches the toolchain and builds the libc++.
tests=$(bazel query 'kind(cc_test, //...)')
[[ -n "$tests" ]] || { echo "no tests to run" >&2; exit 1; }
symbolizer=$(bazel cquery --config=msan --output=files @llvm_msan_distribution//:bin/llvm-symbolizer)
output_base=$(bazel info output_base 2>/dev/null)
[[ -x "$output_base/$symbolizer" ]] || { echo "no llvm-symbolizer at $output_base/$symbolizer" >&2; exit 1; }

# Line tables, so that a report gives file and line and not only the function: fastbuild compiles
# without them and links with -Wl,-S, which would strip them again. Here and not in .bazelrc,
# because a --copt there would reach the ARM compiler too, which does not know it; nothing this
# script builds is for the board.
# shellcheck disable=SC2086 # one label per word
bazel test --config=msan --copt=-gline-tables-only --strip=never \
    --test_env=MSAN_SYMBOLIZER_PATH="$output_base/$symbolizer" "$@" $tests
