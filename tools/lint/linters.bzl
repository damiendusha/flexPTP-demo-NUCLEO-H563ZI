"""The lint aspects. Phase 4 of docs/static_analysis_plan.md.

    bazel build --config=target --aspects=//tools/lint:linters.bzl%clang_tidy_target \\
        --output_groups=rules_lint_human //projects/...
"""

load("@aspect_rules_lint//lint:clang_tidy.bzl", "lint_clang_tidy_aspect")
load("@aspect_rules_lint//lint:cppcheck.bzl", "lint_cppcheck_aspect")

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

# cppcheck on the same targets, with BCR's cppcheck (patches/cppcheck). Each target's include
# paths and defines come from Bazel (the defines through patches/aspect_rules_lint), so cppcheck
# sees the HAL and kernel headers and checks the configuration that is built. What remains here:
#   --platform=arm32-wchar_t4   the board's sizes, and its unsigned char; was unix32
#   -D__GNUC__=15               the compiler's own macro, which CMSIS's cmsis_compiler.h selects on
#   --enable=warning,portability and the suppressions: as the apt job had them. missingInclude is
#                               no longer suppressed -- every header is on the path now -- but the
#                               C library's are cppcheck's to model (std.cfg), not to read.
#   *:external/*, *:third_party/*  findings in vendored code, which reaches here through headers
_CPPCHECK_ARGS = [
    "--enable=warning,portability",
    "--inline-suppr",
    "--platform=arm32-wchar_t4",
    "-D__GNUC__=15",
    "--suppress=missingIncludeSystem",
    "--suppress=unmatchedSuppression",
    "--suppress=*:external/*",
    "--suppress=*:third_party/*",
]

# For --config=target only, like clang_tidy_target: the platform and __GNUC__ describe the board.
cppcheck_target = lint_cppcheck_aspect(
    binary = Label("@cppcheck//:cppcheck"),
    args = _CPPCHECK_ARGS,
)

# The host's build of first-party code: the Cortex-M33 shims, the Ethernet model, the driver's test
# rig, the GoogleTest files, and the host builds of the units the board also runs. Same checks, but
# none of the board's arguments: this is x86-64, its own headers, and GCC's host libstdc++.
clang_tidy_host = lint_clang_tidy_aspect(
    binary = Label("//tools/lint:clang_tidy"),
    global_config = [Label("//:.clang-tidy")],
    lint_target_headers = True,
    angle_includes_are_system = True,
    deps = [Label("@clang_tidy_release//:resource_headers")],
    rule_kinds = ["cc_library", "cc_binary", "cc_test"],
    # Less what GoogleTest's own idioms trip, appended to .clang-tidy's list by clang-tidy itself:
    # every TEST() registers through a static whose constructor may throw (cert-err58-cpp and its
    # bugprone twin, 176 of them); fixtures keep their state in public members and optional<>s
    # emplaced in SetUp(), which the optional check cannot see (72 and 27); and const-correctness
    # is style in a test. Measured on the host build, 2026-11-29.
    args = ["--checks=-cert-err58-cpp,-bugprone-throwing-static-initialization," +
            "-bugprone-unchecked-optional-access,-misc-non-private-member-variables-in-classes," +
            "-misc-const-correctness"],
)

cppcheck_host = lint_cppcheck_aspect(
    binary = Label("@cppcheck//:cppcheck"),
    rule_kinds = ["cc_library", "cc_binary", "cc_test"],
    args = [
        "--enable=warning,portability",
        "--inline-suppr",
        "--platform=unix64",
        "--suppress=missingIncludeSystem",
        "--suppress=unmatchedSuppression",
        "--suppress=*:external/*",
        "--suppress=*:third_party/*",
    ],
)
