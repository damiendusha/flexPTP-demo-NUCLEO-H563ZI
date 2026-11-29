# cppcheck patches

One patch to BCR's `cppcheck` module (2.20.0), applied through `single_version_override` in
`MODULE.bazel`. It changes the module's BUILD overlay only, not cppcheck's sources. Phase 5 of
[`docs/static_analysis_plan.md`](../../docs/static_analysis_plan.md).

BCR's module builds on Bazel 9 and prints its version, which is as far as it works. Two packaging
defects, either of which makes it useless, and the second of which makes it useless silently:

| Defect | What it did | Fix |
|---|---|---|
| No `cfg/` beside the binary | cppcheck cannot analyse anything without its library configurations, `std.cfg` first. The overlay compiles it with `FILESDIR` set to `"."` -- so it looks in `./cfg`, wherever it is run -- and attaches none of the 51 `cfg/` files. It refused every file: "Failed to load std.cfg. Your Cppcheck installation is broken". | cppcheck also looks beside its own executable, through `/proc/self/exe`. The binary is built as `bin/cppcheck`, `cfg/` and `platforms/` are copied to `bin/cfg/` and `bin/platforms/` as its data, and `FILESDIR` is no longer defined. `:cppcheck` is an alias, so the label is unchanged. |
| 22 of its 25 checks missing | Each check registers itself through a static object in its own `lib/check*.cpp`, which nothing references. Linked as an ordinary static library, the linker kept only the 3 objects something did reference. cppcheck then ran, found nothing an out-of-bounds or a null-pointer check would, and returned 0. | `alwayslink = True` on `cppcheck_core`. `--doc` lists 25 checks, as the distribution's binary does. |

The second is why "it runs" was never the test. A probe was: an out-of-bounds write that
cppcheck 2.19 from apt reports, which this build reported only after the second fix, and the same
write sized by a HAL macro, which only this build can see (the apt job had no HAL headers).

## Retiring it

Both are worth offering to the BCR entry, and a PR is drafted, as `cppcheck@2.20.0.bcr.1`, in
[`tools/upstream/bcr/`](../../tools/upstream/bcr/cppcheck-2.20.0.bcr.1.md); its overlay makes
the same two changes, with skylib's `copy_file` in place of the genrule, and adds a test module
that fails on either defect. Until a fixed version is published, this stays. When
one is, drop `patches` from the `single_version_override` (or the override with it) and check the
probes again: a plain `bazel build @cppcheck//:cppcheck` that analyses nothing looks exactly
like one that works.
