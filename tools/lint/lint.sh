#!/usr/bin/env bash
# clang-tidy and cppcheck over every first-party library the two firmwares link, as the board
# builds them; and then over the host's build of first-party code.
#
#   tools/lint/lint.sh [extra bazel build flags]
#
# Fails on any finding: every check .clang-tidy enables is an error, and so is every cppcheck
# report. The aspects, the tools and their arguments are in tools/lint/linters.bzl; the
# configuration is --config=lint in .bazelrc.
# Vendored code compiled in-tree (flexPTP's half of flexptp_library, lwIP's sys_arch.c, ARM's
# CMSIS-RTOS wrapper) is tagged no-lint and skipped. Phases 4 and 5 of docs/static_analysis_plan.md.
set -euo pipefail
cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/../.."

firmwares="//projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo:flexptp-demo"
firmwares+=" + //projects/flexptp_demo_stm32h563/flexptp_freertos_lwip_demo:flexptp-demo-freertos"

# Its own line, so a failed query fails the script instead of leaving bazel build nothing to do.
targets=$(bazel query "kind('cc_library', deps(${firmwares})) intersect //projects/..." 2>/dev/null)
[[ -n "$targets" ]] || { echo "no targets to lint" >&2; exit 1; }

# shellcheck disable=SC2086 # one label per word
bazel build --config=lint "$@" $targets

# Then the host's build of every first-party target: what only the host runs (the shims, the
# Ethernet model, the test rigs, the GoogleTest files) and the host builds of what both run.
# Vendored code compiled in-tree for the tests is tagged no-lint, as above.
bazel build --config=lint_host "$@" //projects/... //patches/... //tools/...
