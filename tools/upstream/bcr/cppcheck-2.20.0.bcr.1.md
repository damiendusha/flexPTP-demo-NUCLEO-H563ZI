cppcheck@2.20.0 builds and prints its version, but it cannot check any code. Two packaging defects in the overlay's `BUILD.bazel` cause this. The second one fails silently.

1. **`std.cfg` is never found.** The overlay compiles `cli/` with `FILESDIR="."`, so cppcheck looks for `./cfg/std.cfg` relative to the working directory, and nothing puts `cfg/` there. Every run stops:
   ```
   cppcheck: Failed to load library configuration file 'std.cfg'. File not found
   Failed to load std.cfg. Your Cppcheck installation is broken, please re-install. The Cppcheck binary was compiled with FILESDIR set to "." and will therefore search for std.cfg in ./cfg.
   ```
2. **22 of the 25 checks are not linked.** Each check registers itself through a static instance in its own `lib/check*.cpp`, and nothing else references it. When `cppcheck_core` is linked as an ordinary static library, the linker keeps only the 3 objects that something does reference: `cppcheck --doc` lists 3 checks here, and 25 once every object is linked. With only (1) fixed, cppcheck runs on the code, reports nothing the bounds, null-pointer and other missing checks would find, and exits 0.

## Changes

These change the overlay and `MODULE.bazel` only. The source archive and its integrity are those of 2.20.0.

- `alwayslink = True` on `cppcheck_core`.
- The `FILESDIR` define is removed. Without it, cppcheck looks for `cfg/` and `platforms/` beside its own executable, which it finds through `/proc/self/exe`, `_NSGetExecutablePath` or `GetModuleFileName`. So the binary is now built as `//:bin/cppcheck`, with `cfg/*.cfg` and `platforms/*.xml` copied beside it by skylib's `copy_file` as its `data`. It moves one directory down because a copy at the top level would share its label with the source file it copies. `//:cppcheck` is an alias of `//:bin/cppcheck`, so the public label does not change.
- `MODULE.bazel` adds `bazel_skylib` 1.8.2, for `copy_file`.
- A `bcr_test` test module runs the built cppcheck on a three-line probe containing an out-of-bounds write. It requires exit status 1 and an `arrayIndexOutOfBounds` finding, so presubmit checks that cppcheck finds something, not only that it builds. It runs on Linux and macOS with Bazel 7, 8 and 9. Windows is left out because the test is an `sh_test`; `verify_targets` is unchanged and still builds on Windows.

## Testing

I ran presubmit locally with `tools/setup_presubmit_repos.py` against this branch, on Linux x86-64, after `bazel clean --expunge` for each run:

| Task | Bazel 7.7.3 | 8.9.0 | 9.3.3 |
|---|---|---|---|
| `verify_targets`: `@cppcheck//:cppcheck` | pass | pass | pass |
| `bcr_test`: `//...` | pass | pass | pass |

The test module catches each defect on its own (Bazel 9):

| Overlay | cppcheck on the probe | `bcr_test` |
|---|---|---|
| 2.20.0 as published | "Failed to load std.cfg", exit 1 | fails: the out-of-bounds write was not reported |
| `cfg/` fix only | no findings, exit 0 | fails: expected exit 1, got 0 |
| this PR | `arrayIndexOutOfBounds`, exit 1 | passes |

I did not run macOS or Windows locally.

## Validation notes

`bcr_validation.py` passes, with two expected exceptions:

- **Unstable source URL.** This version uses the same `archive/refs/tags/2.20.0.tar.gz` URL as 2.20.0, which merged with `skip_check unstable_url` (#8360). cppcheck's 2.20.0 release has no source asset, only an MSI.
- **`presubmit.yml` differs from 2.20.0's.** The difference is the added `bcr_test_module`; `verify_targets` is unchanged.

cc @asymingt, as the module's maintainer.

I found both defects while setting up cppcheck as a `rules_lint` aspect for an embedded firmware project.

🤖 Generated with [Claude Code](https://claude.com/claude-code)
