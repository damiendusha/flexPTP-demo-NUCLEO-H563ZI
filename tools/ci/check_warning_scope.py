#!/usr/bin/env python3
"""Check that every first-party compile is under the warnings it should be.

    tools/ci/check_warning_scope.py            # exit 1, naming each hole, if there is one

Asks `bazel aquery` for every compile action of both firmwares (in dbg and opt), of every
host test and of every fuzzer, classifies each by where its source comes from, and checks its flags:

    on the board, first-party   -Wall -Wextra -Werror, and never -w
                                and assembly -Wa,--fatal-warnings as well
    on the host, first-party    -Wall -Wextra, and never -w
    vendored                    anything: its warnings are not this project's to fix

Why it exists: a warning gate is only as wide as the compiles it reaches, and twice a first-party
file sat outside it without anything noticing. flexptp_library() compiled the hardware port and
the NetX Duo NSD inside flexPTP's own library, under its -w, which inhibits every warning
wherever it appears on the command line -- an unused variable added to nsd_netxduo.c built. The
host tests' fakes and shims were in the same position, inside libraries that put -w on the code
beside them. Both were found by looking, which is what this makes routine.

Vendored means a source from another repository (external/), from third_party/, or one of the
few in-tree files listed in IN_TREE_VENDORED with the reason it is treated that way. First-party
assembly is preprocessed (-x assembler-with-cpp), so it takes the C flags for its #if lines, and
the assembler's own warnings are what -Wa,--fatal-warnings makes fatal (phase 3, item 5).
"""
import json
import pathlib
import subprocess
import sys

WORKSPACE = pathlib.Path(__file__).resolve().parents[2]

FIRMWARES = [
    "//projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo:flexptp-demo",
    "//projects/flexptp_demo_stm32h563/flexptp_freertos_lwip_demo:flexptp-demo-freertos",
]

# In-tree sources that are somebody else's code, and so are compiled like vendored code.
IN_TREE_VENDORED = {
    # lwIP contrib's FreeRTOS port (Simon Goldschmidt), copied in when the FreeRTOS firmware was
    # seeded; its BUILD target says so and compiles it with -w.
    "projects/flexptp_demo_stm32h563/flexptp_freertos_lwip_demo/lwip_port/sys_arch.c",
}

# The fuzz targets' corpus replays: rules_fuzzing's tests, not cc_test, which reach the harnesses
# through a transition. Under --config=fuzz, the same tests reach the libFuzzer builds of them.
FUZZ_TESTS = 'attr(tags, "\\bfuzz-test\\b", tests(//...))'

ASSEMBLY = (".s", ".S")

BOARD_REQUIRED = ("-Wall", "-Wextra", "-Werror")
BOARD_ASSEMBLY_REQUIRED = BOARD_REQUIRED + ("-Wa,--fatal-warnings",)
HOST_REQUIRED = ("-Wall", "-Wextra")


def is_vendored(src):
    # A source generated inside another repository is under bazel-out/<configuration>/bin/ and
    # then external/: hermetic-llvm's glibc link stubs, which only the fuzzers' query reaches.
    parts = pathlib.PurePosixPath(src).parts
    if len(parts) > 3 and parts[0] == "bazel-out" and parts[2] == "bin":
        src = "/".join(parts[3:])
    return src.startswith(("external/", "third_party/")) or src in IN_TREE_VENDORED


def is_board(arguments):
    return "arm-none-eabi-" in pathlib.PurePath(arguments[0]).name


def holes(actions):
    """(source, what is wrong) for each first-party compile outside its warnings."""
    found = []
    for action in actions:
        args = action["arguments"]
        if "-c" not in args:
            continue
        src = args[args.index("-c") + 1]
        if is_vendored(src):
            continue
        where = "board" if is_board(args) else "host"
        if "-w" in args:
            found.append((src, f"{where}: -w silences every warning"))
            continue
        if where == "host":
            required = HOST_REQUIRED
        else:
            required = BOARD_ASSEMBLY_REQUIRED if src.endswith(ASSEMBLY) else BOARD_REQUIRED
        missing = [f for f in required if f not in args]
        if missing:
            found.append((src, f"{where}: no {' '.join(missing)}"))
    return found


def aquery(flags, expr):
    out = subprocess.run(
        ["bazel", "aquery", *flags, "--output=jsonproto", f'mnemonic("CppCompile", {expr})'],
        cwd=WORKSPACE, capture_output=True, text=True, check=True,
    ).stdout
    return json.loads(out).get("actions", [])


def main():
    firmware = " + ".join(FIRMWARES)
    queries = [
        ("board, dbg", ["--config=dbg"], f"deps({firmware})"),
        ("board, opt", ["--config=opt"], f"deps({firmware})"),
        ("host tests", [], f"deps(kind(cc_test, //...) + {FUZZ_TESTS})"),
        ("fuzzers", ["--config=fuzz"], f"deps({FUZZ_TESTS})"),
    ]
    bad = set()
    for label, flags, expr in queries:
        actions = aquery(flags, expr)
        found = holes(actions)
        print(f"{label}: {len(actions)} compiles, {len(found)} outside their warnings")
        bad.update(found)
    for src, why in sorted(bad):
        print(f"  {src}: {why}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
