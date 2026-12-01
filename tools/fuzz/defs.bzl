"""fuzz_test: a rules_fuzzing cc_fuzz_test, with its harness linted and its seeds generated.

Phase 8 of docs/static_analysis_plan.md; tools/fuzz/README.md says how to run the fuzzers.
"""

load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library", "cc_test")
load("@rules_fuzzing//fuzzing:cc_defs.bzl", "cc_fuzz_test")

def fuzz_test(name, srcs, deps, seeds_srcs, seeds_deps = [], copts = [], linkopts = [], size = "small", **kwargs):
    """One fuzz target, in the package that calls this.

    Declares:
      <name>_harness    the harness, LLVMFuzzerTestOneInput: an ordinary library, so that the lint
                        and the warning gates reach it (the fuzzer binary is manual, so //...
                        patterns skip it)
      <name>            rules_fuzzing's regression test, replaying the corpus: fuzz/<name>/seeds
                        and fuzz/<name>/crashes, the inputs of crashes since fixed. Under
                        --config=fuzz, also <name>_run, the fuzzer
      <name>_seeds      writes fuzz/<name>/seeds: `bazel run` it after changing the input format
      <name>_seeds_test fails if the committed seeds are not what <name>_seeds writes

    Args:
      name: the target's name; by convention <what>_fuzz.
      srcs: the harness's sources.
      deps: what the harness tests, and what it needs to.
      seeds_srcs: the seed generator's sources, whose main() calls fuzz::seeds_main().
      seeds_deps: what the generator needs.
      copts: for the harness.
      linkopts: for the fuzzer and the regression test's binary.
      size: the regression test's size.
      **kwargs: passed to the regression test (tags, timeout).
    """
    seeds = "fuzz/%s/seeds" % name
    seeds_path = (native.package_name() + "/" + seeds) if native.package_name() else seeds

    cc_library(
        name = name + "_harness",
        testonly = True,
        srcs = srcs,
        copts = copts,
        deps = deps + ["//tools/fuzz:input"],
        alwayslink = True,
    )

    cc_fuzz_test(
        name = name,
        corpus = native.glob(
            [
                seeds + "/*",
                "fuzz/%s/crashes/*" % name,
            ],
            # Empty only until the generator first runs; <name>_seeds_test fails until it has.
            allow_empty = True,
        ),
        size = size,
        linkopts = linkopts,
        # To the raw binary, the one target the macro does not already mark: the harnesses
        # depend on test fakes.
        testonly = True,
        deps = [
            ":" + name + "_harness",
            "//tools/fuzz:support",
        ],
        **kwargs
    )

    cc_binary(
        name = name + "_seeds",
        testonly = True,
        srcs = seeds_srcs,
        args = [
            "--write",
            seeds_path,
        ],
        deps = seeds_deps + ["//tools/fuzz:seeds"],
    )

    cc_test(
        name = name + "_seeds_test",
        size = "small",
        srcs = seeds_srcs,
        args = [
            "--check",
            seeds_path,
        ],
        data = native.glob([seeds + "/*"], allow_empty = True),
        deps = seeds_deps + ["//tools/fuzz:seeds"],
    )
