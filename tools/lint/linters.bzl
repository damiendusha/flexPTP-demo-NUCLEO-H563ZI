"""The lint aspects. Phase 4 of docs/static_analysis_plan.md.

    bazel build --config=target --aspects=//tools/lint:linters.bzl%clang_tidy_target \\
        --output_groups=rules_lint_human //projects/...
"""

load("@aspect_rules_lint//lint:clang_tidy.bzl", "lint_clang_tidy_aspect")

# The pinned Arm GNU toolchain, as the execroot sees it, and its GCC's version directory.
_ARM = "external/+http_archive+arm_gnu_toolchain"
_GCC_VERSION = "15.3.1"

# The board's build as clang can read it. rules_lint passes clang-tidy each target's own compile
# flags (less the -W ones), which for the board are arm-none-eabi-gcc's; what it cannot supply is
# what that GCC knows without being told -- its target, and where newlib and libstdc++ live. Left
# out, clang analyses for the host: x86-64 layouts and the build machine's /usr/include, which is
# neither the board's code nor hermetic. GCC's own builtin-header directory is deliberately not
# here: clang has its own (stddef.h, stdint.h, arm_acle.h), and GCC's use GCC-only builtins. The
# C++ directories are -cxx-isystem, which applies to C++ compiles only.
#
# And none of clang's own defaults beyond its builtin headers: -nostdlibinc drops the standard
# system directories, so nothing from the build machine can be found by accident, and -nostdinc++
# drops clang's libc++ -- which it reaches for on a bare-metal target, has no __config_site for
# arm-none-eabi, and is not the library the board links. The board's is libstdc++.
_ARM_ARGS = [
    "--extra-arg-before=--target=arm-none-eabi",
    "--extra-arg=-nostdlibinc",
    "--extra-arg=-nostdinc++",
    "--extra-arg=-isystem",
    "--extra-arg=" + _ARM + "/arm-none-eabi/include",
    "--extra-arg=-cxx-isystem",
    "--extra-arg=" + _ARM + "/arm-none-eabi/include/c++/" + _GCC_VERSION,
    "--extra-arg=-cxx-isystem",
    "--extra-arg=" + _ARM + "/arm-none-eabi/include/c++/" + _GCC_VERSION + "/arm-none-eabi/thumb/v8-m.main+fp/hard",
    "--extra-arg=-cxx-isystem",
    "--extra-arg=" + _ARM + "/arm-none-eabi/include/c++/" + _GCC_VERSION + "/backward",
]

# For --config=target only: these arguments describe the board, and are wrong for a host build.
clang_tidy_target = lint_clang_tidy_aspect(
    binary = Label("//tools/lint:clang_tidy"),
    global_config = [Label("//:.clang-tidy")],
    lint_target_headers = True,
    angle_includes_are_system = True,
    args = _ARM_ARGS,
    deps = [Label("@clang_tidy_release//:resource_headers")],
)
