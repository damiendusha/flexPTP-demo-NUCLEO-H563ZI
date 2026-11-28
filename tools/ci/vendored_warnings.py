#!/usr/bin/env python3
"""What the vendored code would say if it were not compiled with -w. A report, not a gate.

    tools/ci/vendored_warnings.py [--config=opt|dbg]

Takes every vendored compile of both firmwares from `bazel aquery` -- so the flags are the real
ones -- and re-runs it in the execroot without -w, with -Wall -Wextra, compiling to /dev/null so
that the optimiser's warnings (-Wmaybe-uninitialized, -Wstringop-*, ...) run too. Prints each
distinct warning, grouped by repository.

Why: -w is what keeps the first-party -Werror gate meaningful (a warning in NetX Duo is not this
project's to fix), but the defects behind a warning might be -- U9 was a -Wtype-limits warning
under flexPTP's -w. Run it when a vendored pin or the compiler moves. First run and its triage:
docs/static_analysis_plan.md, phase 3, item 3.

It also sees the first-party code that only vendored compiles include, which no gate does:
the flexptp_options.h macros expand inside flexPTP's own sources.
"""
import argparse
import collections
import concurrent.futures
import json
import os
import pathlib
import re
import subprocess

WORKSPACE = pathlib.Path(__file__).resolve().parents[2]
FIRMWARES = [
    "//projects/flexptp_demo_stm32h563/flexptp_threadx_netx_demo:flexptp-demo",
    "//projects/flexptp_demo_stm32h563/flexptp_freertos_lwip_demo:flexptp-demo-freertos",
]
WARNING = re.compile(r"^(\S+?):(\d+):\d+: warning: (.*?) \[-W([a-z0-9-]+)(?:=[^\]]*)?\]$", re.M)


def bazel(*args):
    return subprocess.run(["bazel", *args], cwd=WORKSPACE, check=True, capture_output=True, text=True).stdout


def unsilenced(args):
    """The compile without -w and its outputs, with the warnings asked for."""
    skip = set()
    for flag in ("-o", "-MF"):
        if flag in args:
            i = args.index(flag)
            skip |= {i, i + 1}
    cmd = [a for i, a in enumerate(args) if i not in skip and a != "-w" and a != "-MD"]
    return cmd + ["-Wall", "-Wextra", "-Wno-unused-parameter", "-o", "/dev/null"]


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--config", default="opt", choices=["opt", "dbg"])
    cfg = f"--config={parser.parse_args().config}"

    bazel("build", cfg, *FIRMWARES)  # the execroot must hold every input, generated headers too
    root = bazel("info", cfg, "execution_root").strip()
    actions = json.loads(bazel("aquery", cfg, "--output=jsonproto",
                               f'mnemonic("CppCompile", deps({" + ".join(FIRMWARES)}))'))["actions"]
    jobs = []
    for action in actions:
        args = action["arguments"]
        src = args[args.index("-c") + 1]
        if src.startswith(("external/", "third_party/")) and not src.endswith((".s", ".S")):
            jobs.append(unsilenced(args))

    def run(cmd):
        return subprocess.run(cmd, cwd=root, capture_output=True, text=True)

    found, failed = {}, 0
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        for r in pool.map(run, jobs):
            failed += r.returncode != 0
            for path, line, text, flag in WARNING.findall(r.stderr):
                found[(path, int(line), flag)] = text

    print(f"{cfg}: {len(jobs)} vendored compiles, {len(found)} distinct warnings, {failed} failed to run")
    groups = collections.defaultdict(list)
    for (path, line, flag), text in sorted(found.items()):
        repo = re.match(r"(?:external/\+[^+]*\+)?([^/]+)", path).group(1)
        groups[repo].append(f"  {path}:{line} [-W{flag}] {text}")
    for repo, lines in groups.items():
        print(f"{repo} ({len(lines)})")
        print("\n".join(lines))
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
