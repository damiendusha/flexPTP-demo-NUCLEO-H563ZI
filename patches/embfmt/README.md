# embfmt patches

Patches against the pinned embfmt revision (`670a349`), applied **by the Bazel fetch**, in order.

`//bazel/repositories.bzl` lists them in the `patches` attribute of the `new_git_repository`
for `@embfmt`, so they are part of fetching the dependency: the patched tree is what lands in
the repository cache, keyed by content.

That is why these files cannot be deleted even though the submodules and `build.sh` are gone --
they are an input to the build, not a manual step.

## Applying

Nothing to do: `bazel build` applies them. There is no longer a working tree that can be
pristine, patched, or -- the state `build.sh` had to detect and refuse -- neither, which is what
retired the old `--check-patches` gate.

To inspect the patched sources — they are in Bazel's repository cache, not in the checkout:

```bash
bazel build //projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo:flexptp-demo   # or any target that uses it
ls "$(bazel info output_base)/external/+vendored+embfmt"
```

## Building without it

There is no working tree to revert. To build against unpatched embfmt — to see a defect come
back, say — remove the patch from the `patches` list of `@embfmt` in `//bazel/repositories.bzl`,
run `bazel mod deps --lockfile_mode=update`, and rebuild; put it back the same way.

## Contents

### `0001-formatting-fixes.patch` — **permanent, keep**

Two fixes, both target-independent and both worth reporting upstream. Full analysis in
[`docs/port_review.md`](../../projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo/docs/port_review.md) under F60.

| Change | Why |
|---|---|
| Accept `ll` as a length modifier | `process_format_word()` consumed only one `l`, so `%lld` fell through as an unknown conversion: the argument was skipped and the trailing `d` printed as literal text. flexPTP uses `__PRI64_PREFIX` (`"ll"` under newlib) throughout, so the mean path delay, the measured Sync period and the coarse-correction message were all unprintable. `LEN_LONG` already reads 64-bit arguments, so nothing downstream needed changing |
| Print `nan` / `inf` / `-inf` | `pfn_double()` had no non-finite path. It splits the value with `(uint64_t)d`, and Arm's `VCVT` returns 0 for NaN — so a NaN printed as `0.0000`, indistinguishable from a genuine zero. That is what disguised F59 as a working servo |
| Normalise before rounding in `%e` | The fixed-point rounding constant (`0.51e-7` at default precision) was added *before* the exponent was normalised, so any value below it was swallowed and printed as the constant itself. `1e-16` came out as `5.100000e-8`, and **zero** printed as `5.100000e-8` too. This is what `ptp servo st\|sg\|stm` were reporting (F66) |
| Fix the rounding carry | When rounding carried into a new integer digit, the fraction had `10` subtracted instead of `10^precision`. `9.9999999` printed as `10.999990` and `1.9999999` as `2.999990` — **in `%f` as much as `%e`**, since the code is shared (F66) |

Verified by compiling the module for the host and formatting `nan("")`, `%lld`, `%llu`, the
three servo variances, zero, and values that straddle a rounding carry — before and after —
and then on the target, where `ptp servo st|sg|stm` now report `1.000000e-16`,
`1.000000e-12` and `5.000000e-11` instead of three variations on `5.1e-8`.

One residual, left alone: `%e` renders a mantissa that rounds up to ten as `10.000000e+0`
rather than re-normalising to `1.000000e+1`, and the exponent is not zero-padded (`e+0`, not
`e+00`). Both are cosmetic, the value is correct, and nothing in this project prints `%e`
outside the three servo commands.

### `0002-long-is-long.patch` — **permanent, keep**

| Change | Why |
|---|---|
| `l` reads a `long`, `ll` a `long long` | `pfn_integer()` read 64 bits for either, which is right only where `long` is 64-bit. On this target `%lu` took two words for a 32-bit argument and misprinted it and every conversion after it: `osinfo` once gave the C++ standard as `C++867591983928594`, and was given a cast to `unsigned` and `%u` to print `202002`. 0001's `ll` fix leaned on the old reading ("`LEN_LONG` already reads 64-bit arguments"); `ll` now has a length of its own |

What it unblocked is why it exists: `MSG()` is declared `format(printf, 1, 2)`
(`lib/io/standard_output.h`), which is only honest once every length embfmt accepts means what
GCC's check assumes. Before, the attribute would have been worse than none -- GCC's fix-it for a
`uint32_t` passed to `%u` is `%lu`, the one case that was broken. See
[`docs/static_analysis_plan.md`](../../docs/static_analysis_plan.md), phase 3, item 2.

Verified on the target, because the host cannot show it: `long` is 64-bit there, the one place
the old reading was right. `osinfo` prints `__cplusplus` with `%lu` and no cast, and the HIL check
`cpp_ctor` fails on any number that is not a real `__cplusplus` value.
