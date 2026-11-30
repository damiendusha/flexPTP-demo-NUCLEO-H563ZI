#!/usr/bin/env python3
"""Worst-case stack depth of every thread, and of the main stack, from the linked image.

    stack_bound.py --elf IMAGE.elf --objdump OBJDUMP --nm NM --table FIRMWARE.toml [--report]

Phase 7 of docs/static_analysis_plan.md; README.md beside this file says how to read a failure
and how to keep the table. In short:

  frames      each function's, from its own instructions: every push, vpush, `sub sp, #n` and
              pre-indexed store to sp, added up. Added up rather than followed, so a function
              with two epilogues or a shrink-wrapped prologue is never under-counted.
  calls       `bl` and `blx` to an address, and `b` into another function (a tail call, or a
              jump into its shared tail). An indirect call -- `blx rN`, `bx rN`, a load into pc -- is resolved
              through the table, which lists for each function that makes one every function it
              can reach that way.
  threads     each thread's entry, from the table, with its stack. On top of its deepest call
              chain a thread's stack holds what an interrupt pushes onto it -- the core's
              exception frame -- and what the kernel saves there when it switches the thread out.
  main stack  the reset path, then every interrupt handler that can be active at once: one per
              priority level, each with its own exception frame, since a handler preempts only a
              lower priority. Its size is the image's _Min_Stack_Size.

It fails on a bound plus margin over its stack, and on anything that would make the bound a
guess: an indirect call in a function the table does not list, recursion, a stack adjusted by a
run-time amount, a function whose address is taken and which the table does not account for, or
a table entry that names nothing in the image.

No third-party module: python3 and the toolchain's own objdump and nm.
"""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
import tomllib
from dataclasses import dataclass, field

# ---------------------------------------------------------------------------------------------
# The image
# ---------------------------------------------------------------------------------------------

CODE_TYPES = set("tTwW")
REG = {f"r{i}": i for i in range(16)} | {"sb": 9, "sl": 10, "fp": 11, "ip": 12, "sp": 13, "lr": 14, "pc": 15}
COND = r"(?:eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|al)?"
BRANCH = re.compile(rf"^(b|bl|blx|bx){COND}(?:\.n|\.w)?$")
INSN = re.compile(r"^\s*([0-9a-f]+):\s+(\S+)(?:\s+(.*?))?\s*$")
TARGET = re.compile(r"^([0-9a-f]+)\s+<")
IMM = r"#(0x[0-9a-f]+|\d+)"


@dataclass
class Func:
    name: str
    addr: int
    size: int
    frame: int = 0
    calls: set = field(default_factory=set)        # names of directly called functions
    indirect: int = 0                               # indirect call sites
    dynamic: list = field(default_factory=list)     # addresses where sp moves by a register


def reg_count(lst: str) -> int:
    """Registers in an objdump register list, `{r4, r5, lr}` or `{d8-d15}`."""
    n = 0
    for part in lst.strip("{} ").split(","):
        part = part.strip()
        if not part:
            continue
        if "-" in part:
            a, b = (p.strip() for p in part.split("-"))
            if a[0] in "ds" and b[0] == a[0]:
                n += int(b[1:]) - int(a[1:]) + 1
            else:
                n += REG[b] - REG[a] + 1
        else:
            n += 1
    return n


CONDS = ("eq", "ne", "cs", "hs", "cc", "lo", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le", "al")
ALLOCATING = ("push", "vpush", "stmdb", "stmfd", "vstmdb", "sub", "subw")


def unconditional(m: str) -> str:
    """`pusheq` as `push`: an instruction in an IT block, with its condition dropped. Only for the
    mnemonics that take stack, so that `subs` or `bls` are not mistaken for one."""
    if m[-2:] in CONDS and m[:-2] in ALLOCATING:
        return m[:-2]
    return m


def stack_effect(mnem: str, ops: str) -> "tuple[int, bool]":
    """(bytes this instruction takes from sp, whether it moves sp by a run-time amount). A
    conditional one is counted as if it always ran."""
    m = unconditional(mnem.split(".")[0])
    if m == "push" or (m in ("stmdb", "stmfd") and ops.startswith("sp!")):
        return 4 * reg_count(ops[ops.index("{"):]), False
    if m in ("vpush", "vstmdb") and (m == "vpush" or ops.startswith("sp!")):
        lst = ops[ops.index("{"):]
        return (8 if "d" in lst else 4) * reg_count(lst), False
    if m in ("sub", "subw"):
        if re.match(rf"^sp,\s*(?:sp,\s*)?{IMM}$", ops):
            return int(re.search(IMM, ops).group(1), 0), False
        if re.match(r"^sp,\s*(?:sp,\s*)?[a-z]", ops):
            return 0, True
    if m.startswith("str"):
        pre = re.search(rf"\[sp,\s*#-(0x[0-9a-f]+|\d+)\]!", ops)
        if pre:
            return int(pre.group(1), 0), False
    return 0, False


def call_effect(mnem: str, ops: str, prev: str = "") -> "tuple[str, int | None]":
    """('call' | 'tail' | 'indirect' | 'return' | '', target address). `prev` is the previous
    instruction, `mnemonic operands`: a switch compiled to a jump table is `adr rX, table` (which
    objdump prints as `add rX, pc, #n`) and then `ldr.w pc, [rX, rY, lsl #2]`, a branch within
    the function rather than an indirect call."""
    b = BRANCH.match(mnem)
    if b:
        kind = b.group(1)
        t = TARGET.match(ops)
        if t:
            return ("call" if kind in ("bl", "blx") else "tail"), int(t.group(1), 16)
        if kind == "bx" and ops == "lr":
            return "return", None
        if kind in ("blx", "bx"):
            return "indirect", None
        return "", None
    m = mnem.split(".")[0]
    if m in ("pop", "ldm", "ldmia", "ldmfd") and "pc" in ops:
        return "return", None
    if m.startswith("ldr") and re.match(r"^pc,", ops):
        if re.match(r"^pc,\s*\[sp\]", ops):
            return "return", None
        jt = re.match(r"^pc,\s*\[(r\d+),\s*r\d+,\s*lsl #2\]$", ops)
        if jt and re.match(rf"^add(?:\.w)?\s+{jt.group(1)},\s*pc,", prev):
            return "", None
        return "indirect", None
    if m == "mov" and re.match(r"^pc,", ops):
        return "indirect", None
    return "", None


class Image:
    """The linked image's functions, each with its frame, its direct calls, and how many indirect
    calls it makes.

    A function is a code symbol with a size. Hand-written assembly and the C runtime's start-up
    code often have none -- ThreadX's scheduler, `frame_dummy` -- and a symbol without one starts
    a function if it is global, is the target of a `bl`, or has its address taken (the vector
    table and the init array count). Otherwise it is a label inside the code before it, like the
    loops in Reset_Handler. A function ends where the next one starts."""

    @classmethod
    def load(cls, elf: str, objdump: str, nm: str, words: "dict[int, int]") -> "Image":
        return cls(cls._symbols(nm, elf), cls._disassemble(objdump, elf), words)

    def __init__(self, symbols: "dict[str, tuple[int, int, str]]",
                 insns: "list[tuple[int, str, str, str]]", words: "dict[int, int]"):
        """`symbols` as nm gives them, name to (address, size, type); `insns` as
        _disassemble() gives them; `words` as section_words() gives them."""
        self.symbols = symbols
        self.words = words
        self.insns = insns
        called = {t for _, mn, ops, _ in insns for t in [call_target(mn, ops)] if t is not None}
        taken = {w & ~1 for w in words.values() if w & 1}

        # Names that share an address are one function: the vector table's weak handler aliases
        # of Default_Handler, a strong definition over its weak default. The canonical name is
        # the strongest binding, then the first alphabetically; the rest are aliases of it.
        rank = {"T": 0, "t": 1, "W": 2, "w": 3}
        by_addr: "dict[int, list[tuple[int, str, int]]]" = {}
        for n, (a, sz, t) in self.symbols.items():
            if t not in CODE_TYPES:
                continue
            if sz == 0 and t in "tw" and a not in called and a not in taken:
                continue     # a label, not a function
            by_addr.setdefault(a, []).append((rank[t], n, sz))
        self.alias: "dict[str, str]" = {}
        self.funcs: "dict[str, Func]" = {}
        starts = []
        for a, group in by_addr.items():
            group.sort()
            canon = group[0][1]
            for _, n, _ in group:
                self.alias[n] = canon
            starts.append([a, max(g[2] for g in group), canon])
        # A sizeless symbol inside a sized function is another entry point to it, so a label.
        sized = sorted((st[0], st[0] + st[1]) for st in starts if st[1])
        def inside_sized(a: int) -> bool:
            return any(lo < a < hi for lo, hi in sized)
        starts = sorted(st for st in starts if st[1] or not inside_sized(st[0]))
        # And a function runs on to the next one, whatever its size says. Between compiled
        # functions there is only alignment and literal pools; in hand-written assembly a size
        # can be plain wrong -- ThreadX's Cortex-M33 port gives PendSV_Handler and SysTick_Handler
        # 2 bytes each, and their code runs on for dozens.
        end = max((a for a, _, _, _ in insns), default=0) + 4
        for i, st in enumerate(starts):
            nxt = starts[i + 1][0] if i + 1 < len(starts) else max(end, st[0] + st[1])
            st[1] = max(st[1], nxt - st[0])
        self._starts = [tuple(st) for st in starts]
        for a, sz, n in self._starts:
            self.funcs[n] = Func(n, a, sz)
        self.outside: "list[int]" = []
        self._attribute(insns)

    @staticmethod
    def _symbols(nm: str, elf: str) -> "dict[str, tuple[int, int, str]]":
        out = {}
        text = subprocess.run([nm, "-S", "--defined-only", elf], check=True, capture_output=True, text=True).stdout
        for line in text.splitlines():
            f = line.split()
            if len(f) == 4:
                out[f[3]] = (int(f[0], 16) & ~1, int(f[1], 16), f[2])
            elif len(f) == 3:
                out.setdefault(f[2], (int(f[0], 16) & ~1, 0, f[1]))
        return out

    @staticmethod
    def _disassemble(objdump: str, elf: str) -> "list[tuple[int, str, str, str]]":
        """(address, mnemonic, operands, previous instruction) for every instruction."""
        text = subprocess.run([objdump, "-d", "--no-show-raw-insn", elf], check=True,
                              capture_output=True, text=True).stdout
        out, prev = [], ""
        for line in text.splitlines():
            m = INSN.match(line)
            if not m or m.group(2).startswith("."):
                continue
            ops = (m.group(3) or "").split("@")[0].split(";")[0].strip()
            out.append((int(m.group(1), 16), m.group(2), ops, prev))
            prev = f"{m.group(2)} {ops}"
        return out

    def containing(self, addr: int) -> "str | None":
        lo, hi = 0, len(self._starts) - 1
        while lo <= hi:
            mid = (lo + hi) // 2
            a, s, n = self._starts[mid]
            if addr < a:
                hi = mid - 1
            elif addr >= a + s:
                lo = mid + 1
            else:
                return n
        return None

    def _attribute(self, insns: "list[tuple[int, str, str, str]]") -> None:
        for addr, mnem, ops, prev in insns:
            took, dyn = stack_effect(mnem, ops)
            kind, tgt = call_effect(mnem, ops, prev)
            fn = self.containing(addr)
            if fn is None:
                if took or dyn or kind:
                    self.outside.append(addr)
                continue
            f = self.funcs[fn]
            f.frame += took
            if dyn:
                f.dynamic.append(addr)
            if kind == "indirect":
                f.indirect += 1
            elif kind in ("call", "tail"):
                callee = self.containing(tgt)
                if callee is None:
                    self.outside.append(addr)   # a call to an address in no function
                    continue
                # A branch into another function's middle counts as a call to all of it: libgcc's
                # soft-float entry points jump into __adddf3's shared tail, and that tail's pushes
                # and calls are part of the caller's chain. A function's depth, every push it has
                # and its deepest call, bounds an entry anywhere in it.
                if callee != fn:
                    f.calls.add(callee)


def call_target(mnem: str, ops: str) -> "int | None":
    """The address a `bl` or `blx` to an address calls."""
    b = BRANCH.match(mnem)
    if b and b.group(1) in ("bl", "blx"):
        t = TARGET.match(ops)
        if t:
            return int(t.group(1), 16)
    return None


# ---------------------------------------------------------------------------------------------
# The analysis
# ---------------------------------------------------------------------------------------------

def base_name(name: str) -> str:
    """`ptp_perform_correction.part.0` and `.constprop.0` clones are listed under their origin."""
    return name.split(".", 1)[0]


class Problems(list):
    def add(self, msg: str) -> None:
        self.append(msg)


class Analysis:
    def __init__(self, image: Image, table: dict, words: "set[int]"):
        self.img = image
        self.t = table
        self.problems = Problems()
        self.absent: "list[str]" = []     # table names this image does not have: noted, not failed
        self.groups = {k: list(v) for k, v in table.get("groups", {}).items()}
        # Two groups come from the image itself: what __libc_init_array and __libc_fini_array
        # call, the function pointers between the linker's start and end symbols.
        self.groups["init_array"] = (self.array_entries("__preinit_array_start", "__preinit_array_end")
                                     + self.array_entries("__init_array_start", "__init_array_end"))
        self.groups["fini_array"] = self.array_entries("__fini_array_start", "__fini_array_end")
        self.indirect = {k: self.expand(v) for k, v in table.get("indirect", {}).items()}
        self.memo: "dict[tuple[str, frozenset], tuple[int, list[str]]]" = {}
        # Recursion the table bounds: `caller = "callee"` says that call is made at most once on
        # any chain; below it, that one edge is cut.
        self.once = {(k, v) for k, vs in table.get("recursion", {}).items()
                     for v in ([vs] if isinstance(vs, str) else vs)}
        self.words = words

    # -- the table, checked against the image -----------------------------------------------

    def array_entries(self, start: str, end: str) -> "list[str]":
        lo, hi = self.img.symbols.get(start, (0, 0, ""))[0], self.img.symbols.get(end, (0, 0, ""))[0]
        out = []
        for a in range(lo, hi, 4):
            fn = self.img.containing(self.img.words.get(a, 0) & ~1)
            if fn:
                out.append(fn)
        return out

    def expand(self, names: "list[str]") -> "list[str]":
        """Table names with each `@group` replaced by its members."""
        out = []
        for n in names:
            if n.startswith("@"):
                if n[1:] not in self.groups:
                    self.problems.add(f"no group {n}")
                    continue
                out += self.expand(self.groups[n[1:]])
            else:
                out.append(n)
        return out

    def resolve(self, name: str) -> "list[str]":
        """The functions in the image a table name means: itself (or what it is an alias of), or
        its clones."""
        if name in self.img.alias:
            return [self.img.alias[name]]
        return sorted(n for n in self.img.funcs if base_name(n) == name)

    def targets(self, fn: str) -> "list[str] | None":
        for key in (fn, base_name(fn)):
            if key in self.indirect:
                out = []
                for t in self.indirect[key]:
                    out += self.resolve(t)
                return out
        return None

    # -- depth ---------------------------------------------------------------------------------

    def depth(self, fn: str, stack: "tuple[tuple[str, frozenset], ...]" = (),
              barred: frozenset = frozenset()) -> "tuple[int, list[str]]":
        """The deepest chain from `fn`, with the call edges in `barred` cut. A function met again
        with the same edges cut is recursion; met again through a bounded edge, with that edge
        newly cut, it is the bound being counted."""
        if (fn, barred) in self.memo:
            return self.memo[(fn, barred)]
        if (fn, barred) in stack:
            names = [n for n, _ in stack]
            i = stack.index((fn, barred))
            self.problems.add("recursion: " + " -> ".join(names[i:] + [fn]))
            return 0, [fn]
        f = self.img.funcs[fn]
        if f.dynamic:
            self.problems.add(f"{fn} moves sp by a run-time amount at "
                              + ", ".join(f"{a:#x}" for a in f.dynamic))
        callees = set(f.calls)
        if f.indirect:
            t = self.targets(fn)
            if t is None:
                self.problems.add(f"{fn} makes {f.indirect} indirect call(s) the table does not resolve")
            else:
                callees |= set(t)
        best, path = 0, []
        for c in sorted(callees):
            if (fn, c) in barred:
                continue
            below = barred | {(fn, c)} if (base_name(fn), base_name(c)) in self.once else barred
            d, p = self.depth(c, stack + ((fn, barred),), below)
            if d > best:
                best, path = d, p
        self.memo[(fn, barred)] = (f.frame + best, [fn] + path)
        return self.memo[(fn, barred)]

    # -- the roots -----------------------------------------------------------------------------

    def run(self) -> "list[dict]":
        rows = []
        over = self.t.get("thread_overhead", {})
        on_thread = int(over.get("exception_frame", 0)) + int(over.get("context_save", 0))
        shell = over.get("shell")
        margin = float(self.t.get("margin", 0.0))
        for th in self.t.get("thread", []):
            entry = th["entry"]
            names = self.resolve(entry)
            if not names:
                self.problems.add(f"thread {th['name']}: entry {entry} is not in the image")
                continue
            d, p = self.depth(names[0])
            if shell:
                # The shell calls the entry through a pointer and goes on after it returns, so
                # its frame lies under the entry's and its own calls count beside it.
                sh = self.img.funcs.get(self.img.alias.get(shell, shell))
                if sh is None:
                    self.problems.add(f"the thread shell {shell} is not in the image")
                else:
                    others = set(sh.calls) | set(self.targets(sh.name) or [])
                    for c in sorted(others):
                        dc, pc = self.depth(c, ((sh.name, frozenset()),))
                        if dc > d:
                            d, p = dc, pc
                    d += sh.frame
                    p = [sh.name] + p
            rows.append(self._row(th["name"], d + on_thread, int(th["stack"]), margin, p))
        rows.append(self._main_stack(margin))
        self._account()
        if self.img.outside:
            self.problems.add(f"{len(self.img.outside)} instruction(s) that move sp, branch or call are "
                              f"in no function or call into none, the first at {self.img.outside[0]:#x}")
        return rows

    def _row(self, name: str, bound: int, stack: int, margin: float, path: "list[str]") -> dict:
        need = bound + int(stack * margin + 0.999)
        if need > stack:
            self.problems.add(f"{name}: bound {bound} B plus {margin:.0%} margin exceeds its {stack} B stack")
        return {"name": name, "bound": bound, "stack": stack, "free": stack - bound, "path": path}

    def _main_stack(self, margin: float) -> dict:
        ms = self.t.get("main_stack", {})
        size = self.img.symbols.get("_Min_Stack_Size", (0, 0, ""))[0]
        if not size:
            self.problems.add("the image has no _Min_Stack_Size")
        frame = int(ms.get("exception_frame", 104))
        reset, rpath = 0, []
        roots = set()
        for r in ms.get("roots", ["Reset_Handler"]):
            roots |= set(self.resolve(r))
            d, p = self.depth(r)
            if d > reset:
                reset, rpath = d, p
        handlers = {}
        for h, prio in self.t.get("handlers", {}).items():
            for r in self.resolve(h) or [h]:
                handlers[r] = prio
        vec = [v for v in self.vectors() if v not in roots]
        for h in sorted(set(vec)):
            if h not in handlers:
                self.problems.add(f"vector table handler {h} has no priority in the table")
        for h in handlers:
            if h not in vec:
                self.problems.add(f"table handler {h} is not in the vector table")
        per_level: "dict[int, tuple[int, list[str]]]" = {}
        for h, prio in handlers.items():
            if h not in self.img.funcs:
                continue
            d, p = self.depth(h)
            if d + frame > per_level.get(prio, (0, []))[0]:
                per_level[prio] = (d + frame, p)
        nested = sum(v[0] for v in per_level.values())
        path = rpath + [f"+ {len(per_level)} nested handler(s): "
                        + ", ".join(v[1][0] for k, v in sorted(per_level.items()))]
        return self._row("main stack (MSP)", reset + nested, size, margin, path)

    def vectors(self) -> "list[str]":
        """The handlers the vector table points at: words 1.. of g_pfnVectors, the reset entry
        included (word 0 is the initial stack pointer)."""
        a, s, _ = self.img.symbols.get("g_pfnVectors", (0, 0, ""))
        out = []
        for i in range(1, s // 4):
            w = self.img.words.get(a + 4 * i, 0)
            if w:
                n = self.img.containing(w & ~1)
                if n:
                    out.append(n)
        return out

    def _account(self) -> None:
        """Every address-taken function is a thread entry, a handler, an indirect target, or
        listed as unreached with a reason; every table name is in the image."""
        known = set()
        for th in self.t.get("thread", []):
            known |= set(self.resolve(th["entry"]))
        for h in self.t.get("handlers", {}):
            known |= set(self.resolve(h))
        shell = self.t.get("thread_overhead", {}).get("shell")
        if shell:
            known |= set(self.resolve(shell))
        for r in self.t.get("main_stack", {}).get("roots", ["Reset_Handler"]):
            known |= set(self.resolve(r))
        # A name the image does not have is noted rather than failed: the same table serves the
        # dbg, fastbuild and opt images, and what the optimiser inlines away differs between them.
        for caller, ts in self.indirect.items():
            if not self.resolve(caller):
                self.absent.append(caller)
                continue
            for t in ts:
                r = self.resolve(t)
                if not r:
                    self.absent.append(f"{t} (a target of {caller})")
                known |= set(r)
        unreached = self.t.get("unreached", {})
        for u in unreached:
            known |= set(self.resolve(u))
        taken = {n for n, f in self.img.funcs.items() if (f.addr | 1) in self.words}
        for n in sorted(taken - known):
            if base_name(n) not in unreached:
                self.problems.add(f"{n}'s address is taken, and the table does not account for it")


# ---------------------------------------------------------------------------------------------
# Section contents: the vector table, and every word that could be a function's address
# ---------------------------------------------------------------------------------------------

def section_words(objdump: str, elf: str) -> "dict[int, int]":
    """Every aligned 32-bit word of the image's allocated sections, by address. Only those: a dbg
    image's DWARF is full of code addresses, and none of them is a pointer the code can call."""
    headers = subprocess.run([objdump, "-h", elf], check=True, capture_output=True, text=True).stdout
    lines = headers.splitlines()
    alloc = [lines[i].split()[1] for i in range(len(lines) - 1)
             if lines[i].strip()[:1].isdigit() and "ALLOC" in lines[i + 1]]
    args = [objdump, "-s"] + [x for sec in alloc for x in ("-j", sec)] + [elf]
    text = subprocess.run(args, check=True, capture_output=True, text=True).stdout
    out = {}
    for line in text.splitlines():
        m = re.match(r"^ ([0-9a-f]{4,8}) ((?:[0-9a-f]{2,8} ?){1,4})", line)
        if not m:
            continue
        base = int(m.group(1), 16)
        for i, chunk in enumerate(m.group(2).split()):
            if len(chunk) == 8:
                b = bytes.fromhex(chunk)
                out[base + 4 * i] = int.from_bytes(b, "little")
    return out


def main(argv: "list[str]") -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--elf", required=True)
    ap.add_argument("--objdump", required=True)
    ap.add_argument("--nm", required=True)
    ap.add_argument("--table", required=True)
    ap.add_argument("--report", action="store_true", help="print every thread's chain")
    a = ap.parse_args(argv)

    with open(a.table, "rb") as f:
        table = tomllib.load(f)
    words = section_words(a.objdump, a.elf)
    img = Image.load(a.elf, a.objdump, a.nm, words)
    an = Analysis(img, table, set(words.values()))
    rows = an.run()

    print(f"{'stack':24s} {'bound':>6s} {'size':>6s} {'free':>6s}   deepest chain")
    for r in rows:
        chain = " > ".join(r["path"]) if a.report else " > ".join(r["path"][:4]) + (" > ..." if len(r["path"]) > 4 else "")
        print(f"{r['name']:24s} {r['bound']:6d} {r['stack']:6d} {r['free']:6d}   {chain}")
    if an.absent:
        print(f"\nnot in this image, which is fine if another configuration has them: "
              + ", ".join(sorted(set(an.absent))))
    if an.problems:
        print(f"\n{len(an.problems)} problem(s):")
        for p in sorted(set(an.problems)):
            print("  " + p)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
