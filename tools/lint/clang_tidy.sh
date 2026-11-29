#!/usr/bin/env bash
# clang-tidy over every first-party library the two firmwares link, as the board builds them.
#
#   tools/lint/clang_tidy.sh [extra bazel build flags]
#
# Fails on any finding: every check .clang-tidy enables is an error. The aspect, the clang-tidy and
# its arguments are in tools/lint/linters.bzl; the configuration is --config=lint in .bazelrc.
# Vendored code compiled in-tree (flexPTP's half of flexptp_library, lwIP's sys_arch.c, ARM's
# CMSIS-RTOS wrapper) is tagged no-lint and skipped. Phase 4 of docs/static_analysis_plan.md.
set -euo pipefail
cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/../.."

firmwares="//projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo:flexptp-demo"
firmwares+=" + //projects/flexptp_demo_stm32h563/flexptp_freertos_lwip_demo:flexptp-demo-freertos"

# Its own line, so a failed query fails the script instead of leaving bazel build nothing to do.
targets=$(bazel query "kind('cc_library', deps(${firmwares})) intersect //projects/..." 2>/dev/null)
[[ -n "$targets" ]] || { echo "no targets to lint" >&2; exit 1; }

# shellcheck disable=SC2086 # one label per word
bazel build --config=lint "$@" $targets
