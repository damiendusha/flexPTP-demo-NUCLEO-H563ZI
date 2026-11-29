"""GCC's -fanalyzer for the host build of first-party code."""

# GCC's -fanalyzer -- interprocedural double-free, use-after-free, NULL dereference, leak and
# uninitialised-read checking -- on the HOST build of first-party code (finding GI-03). The host
# is the one place this code meets the system compiler, so it costs nothing extra to ask.
#
# Host only, and for a reason beyond speed: the units below are also compiled into both
# firmwares, where first_party_warnings carries -Werror, and an analyzer false positive must not
# be able to break a firmware build. On the host it stays a warning, deliberately -- a checker
# that blocks the suite on a false positive is a checker somebody disables. Bazel prints it only
# from the compile that produces it, so a new finding shows in the run that introduces it.
#
# Never on the GoogleTest files. Analysing one is 20 s to nearly 3 minutes -- spent in gtest and
# the standard library, not in our code -- against under 2 s for any unit here.
#
# And not under --config=msan, which compiles the host build with clang: clang has no -fanalyzer,
# and rejects it as an unknown argument.
HOST_ANALYZER = select({
    "//toolchain:is_cortex_m33": [],
    "@rules_cc//cc/compiler:clang": [],
    "//conditions:default": ["-fanalyzer"],
})
