#!/usr/bin/env bash
# Every fuzz target for a time box each, keeping what each finds between runs -- phase 8 of
# docs/static_analysis_plan.md, and what the nightly workflow (.github/workflows/fuzz.yml) runs.
#
#   tools/fuzz/fuzz.sh [seconds per target, default 60] [label ...]
#
# With no labels, every fuzz target in the repository: the tests tagged fuzz-test, which
# tools/fuzz/defs.bzl's fuzz_test() declares. Each runs through its rules_fuzzing launcher, built
# with --config=fuzz (libFuzzer, ASan and UBSan, from hermetic-llvm), seeded with its committed
# corpus.
#
# FUZZ_OUT (default ~/.cache/flexptp-fuzz) holds a directory per target: corpus/, the inputs it
# found new coverage with, which the next run starts from; and artifacts/, a crash-*, leak-*,
# timeout-* or oom-* file for each failure, which is the input that reproduces it:
#
#   bazel run --config=fuzz //<package>:<target>_bin -- $FUZZ_OUT/<target>/artifacts/crash-...
#
# Every target runs whatever an earlier one found, and the script fails at the end if any did.
set -euo pipefail
cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/../.."

seconds=${1:-60}
[[ "$seconds" =~ ^[0-9]+$ ]] || { echo "usage: $0 [seconds per target] [label ...]" >&2; exit 2; }
shift || true
out=${FUZZ_OUT:-$HOME/.cache/flexptp-fuzz}

if (($#)); then
    targets="$*"
else
    # Its own line, so a failed query fails the script, with Bazel's error on stderr.
    targets=$(bazel query 'attr(tags, "\bfuzz-test\b", tests(//...))')
fi
[[ -n "$targets" ]] || { echo "no fuzz targets" >&2; exit 1; }

launchers=()
for t in $targets; do launchers+=("${t}_run"); done
bazel build --config=fuzz "${launchers[@]}"

# Per input: a hang is a finding, but libFuzzer's default allows 20 minutes for one, longer than
# the whole box. Inputs up to 4 KB: the stateful harnesses read a sequence of steps, and their
# seeds are long. -print_final_stats for the log.
engine_flags=(-timeout=25 -max_len=4096 -print_final_stats=1)

failed=()
for t in $targets; do
    name=${t##*:}
    dir="$out/$name"
    mkdir -p "$dir"
    echo "=== $t: ${seconds}s, into $dir"
    if ! bazel run --config=fuzz "${t}_run" -- \
            --timeout_secs="$seconds" --fuzzing_output_root="$dir" -- "${engine_flags[@]}"; then
        failed+=("$t")
    fi
done

if ((${#failed[@]})); then
    echo
    echo "Failed: ${failed[*]}"
    for t in "${failed[@]}"; do
        ls -1 "$out/${t##*:}/artifacts" 2>/dev/null | sed "s|^|  $out/${t##*:}/artifacts/|"
    done
    exit 1
fi
echo
echo "No failures in ${seconds}s per target: $(echo "$targets" | wc -w) targets"
