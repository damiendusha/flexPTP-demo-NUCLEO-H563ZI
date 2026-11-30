"""stack_bound.py's parsers and its analysis, on synthetic images, and the tables' priorities
against what the board is checked for. See BUILD.bazel for why this is not a py_test."""
import ast
import tomllib
import unittest
from pathlib import Path

import stack_bound as sb

HERE = Path(__file__).resolve().parent


class Frames(unittest.TestCase):
    def test_push_counts_its_registers(self):
        self.assertEqual(sb.stack_effect("push", "{r4, r5, r6, lr}"), (16, False))
        self.assertEqual(sb.stack_effect("push.w", "{r4, r5, r6, r7, r8, r9, sl, fp, lr}"), (36, False))
        self.assertEqual(sb.stack_effect("stmdb", "sp!, {r4, r5}"), (8, False))

    def test_ranges_count_every_register(self):
        self.assertEqual(sb.stack_effect("push", "{r4-r11}"), (32, False))
        self.assertEqual(sb.stack_effect("vpush", "{d8-d15}"), (64, False))
        self.assertEqual(sb.stack_effect("vpush", "{s16-s31}"), (64, False))

    def test_sub_sp_takes_its_immediate(self):
        self.assertEqual(sb.stack_effect("sub", "sp, #16"), (16, False))
        self.assertEqual(sb.stack_effect("sub.w", "sp, sp, #1160"), (1160, False))
        self.assertEqual(sb.stack_effect("subw", "sp, sp, #0x408"), (0x408, False))

    def test_a_pre_indexed_store_to_sp_takes_its_offset(self):
        self.assertEqual(sb.stack_effect("str.w", "r0, [sp, #-4]!"), (4, False))
        self.assertEqual(sb.stack_effect("strd", "r4, r5, [sp, #-8]!"), (8, False))

    def test_a_run_time_adjustment_is_reported(self):
        self.assertEqual(sb.stack_effect("sub", "sp, r3"), (0, True))
        self.assertEqual(sb.stack_effect("sub.w", "sp, sp, r2"), (0, True))

    def test_a_conditional_allocation_is_counted_as_if_it_ran(self):
        self.assertEqual(sb.stack_effect("pusheq", "{r4, lr}"), (8, False))
        self.assertEqual(sb.stack_effect("subne", "sp, #16"), (16, False))
        self.assertEqual(sb.stack_effect("subne", "r5, #1"), (0, False))
        self.assertEqual(sb.stack_effect("subs", "r0, #1"), (0, False))

    def test_what_gives_stack_back_takes_none(self):
        for mnem, ops in (("add", "sp, #16"), ("pop", "{r4, pc}"), ("mov", "sp, r7"),
                          ("ldr", "r3, [sp, #4]"), ("str", "r3, [sp, #4]"), ("sub", "r0, sp, #8")):
            self.assertEqual(sb.stack_effect(mnem, ops), (0, False), (mnem, ops))


class Calls(unittest.TestCase):
    def test_direct_calls_and_tail_calls(self):
        self.assertEqual(sb.call_effect("bl", "8001234 <foo>"), ("call", 0x8001234))
        self.assertEqual(sb.call_effect("b.w", "8001234 <foo>"), ("tail", 0x8001234))
        self.assertEqual(sb.call_effect("beq.n", "8001234 <foo+0x10>"), ("tail", 0x8001234))

    def test_calls_through_a_register_are_indirect(self):
        self.assertEqual(sb.call_effect("blx", "r3"), ("indirect", None))
        self.assertEqual(sb.call_effect("bx", "r3"), ("indirect", None))
        self.assertEqual(sb.call_effect("ldr", "pc, [r3, #4]"), ("indirect", None))

    def test_returns(self):
        self.assertEqual(sb.call_effect("bx", "lr"), ("return", None))
        self.assertEqual(sb.call_effect("pop", "{r4, r5, pc}"), ("return", None))
        self.assertEqual(sb.call_effect("ldr.w", "pc, [sp], #4"), ("return", None))
        self.assertEqual(sb.call_effect("ldmia.w", "sp!, {r4, pc}"), ("return", None))

    def test_a_switch_jump_table_is_not_a_call(self):
        # `adr r3, table` is printed as `add r3, pc, #n`.
        self.assertEqual(sb.call_effect("ldr.w", "pc, [r3, r0, lsl #2]", "add r3, pc, #4"), ("", None))
        self.assertEqual(sb.call_effect("ldr.w", "pc, [r3, r0, lsl #2]", "ldr r3, [r2]"), ("indirect", None))

    def test_not_branches(self):
        for m in ("bic", "bfi", "bkpt", "cbz"):
            self.assertEqual(sb.call_effect(m, "r0, #1")[0], "", m)


# --- the analysis, on synthetic images ------------------------------------------------------

def image(funcs: "dict[str, list[tuple[str, str]]]", sizeless: "tuple[str, ...]" = (),
          words: "dict[int, int] | None" = None, extra: "dict | None" = None) -> sb.Image:
    """An image of `funcs`, each a list of (mnemonic, operands), laid out from 0x1000 at 4 bytes
    an instruction. A call is written `bl <name>` and becomes the address of that function."""
    addr, symbols, layout = 0x1000, {}, {}
    for name, body in funcs.items():
        layout[name] = addr
        size = 0 if name in sizeless else 4 * len(body)
        symbols[name] = (addr, size, "T")
        addr += 4 * len(body)
    insns, prev = [], ""
    for name, body in funcs.items():
        for i, (m, ops) in enumerate(body):
            if ops.startswith("<") and ops.endswith(">"):
                tgt = ops[1:-1]
                ops = f"{layout[tgt]:x} <{tgt}>"
            insns.append((layout[name] + 4 * i, m, ops, prev))
            prev = f"{m} {ops}"
    symbols.update(extra or {})
    return sb.Image(symbols, insns, words or {})


def analyse(img: sb.Image, table: dict) -> sb.Analysis:
    return sb.Analysis(img, table, set(img.words.values()))


class Depth(unittest.TestCase):
    def test_a_chain_adds_up_its_frames(self):
        img = image({"a": [("push", "{r4, lr}"), ("bl", "<b>")],
                     "b": [("push", "{r4, r5, r6, lr}"), ("sub", "sp, #8"), ("bl", "<c>")],
                     "c": [("push", "{lr}"), ("bx", "lr")]})
        d, path = analyse(img, {}).depth("a")
        self.assertEqual(d, 8 + 24 + 4)
        self.assertEqual(path, ["a", "b", "c"])

    def test_the_deepest_callee_wins(self):
        img = image({"a": [("push", "{lr}"), ("bl", "<b>"), ("bl", "<c>")],
                     "b": [("sub", "sp, #100")],
                     "c": [("sub", "sp, #10")]})
        self.assertEqual(analyse(img, {}).depth("a")[0], 104)

    def test_an_unresolved_indirect_call_is_a_problem(self):
        img = image({"a": [("push", "{lr}"), ("blx", "r3")]})
        an = analyse(img, {})
        an.depth("a")
        self.assertTrue(any("indirect" in p for p in an.problems))

    def test_the_table_resolves_an_indirect_call(self):
        img = image({"a": [("push", "{lr}"), ("blx", "r3")], "t": [("sub", "sp, #64")]})
        an = analyse(img, {"indirect": {"a": ["@g"]}, "groups": {"g": ["t"]}})
        self.assertEqual(an.depth("a")[0], 68)
        self.assertFalse(an.problems)

    def test_recursion_is_a_problem(self):
        img = image({"a": [("push", "{lr}"), ("bl", "<b>")], "b": [("push", "{lr}"), ("bl", "<a>")]})
        an = analyse(img, {})
        an.depth("a")
        self.assertTrue(any(p.startswith("recursion") for p in an.problems))

    def test_bounded_recursion_is_counted_once_more(self):
        img = image({"a": [("sub", "sp, #10"), ("bl", "<b>")], "b": [("sub", "sp, #100"), ("bl", "<a>")]})
        an = analyse(img, {"recursion": {"b": "a"}})
        self.assertEqual(an.depth("a")[0], 10 + 100 + 10 + 100)
        self.assertFalse(an.problems)

    def test_a_run_time_stack_adjustment_is_a_problem(self):
        img = image({"a": [("sub", "sp, r3")]})
        an = analyse(img, {})
        an.depth("a")
        self.assertTrue(any("run-time" in p for p in an.problems))

    def test_a_clone_is_listed_under_its_origin(self):
        img = image({"f.part.0": [("push", "{lr}"), ("blx", "r3")], "t": [("sub", "sp, #8")]})
        self.assertEqual(analyse(img, {"indirect": {"f": ["t"]}}).depth("f.part.0")[0], 12)


class Layout(unittest.TestCase):
    def test_a_sizeless_local_label_belongs_to_the_function_before_it(self):
        img = image({"a": [("push", "{lr}")], "loop": [("sub", "sp, #8"), ("bl", "<c>")],
                     "c": [("bx", "lr")]})
        sym = dict(img.symbols)
        sym["loop"] = (sym["loop"][0], 0, "t")
        img2 = sb.Image(sym, img.insns, {})
        self.assertNotIn("loop", img2.funcs)
        self.assertEqual(img2.funcs["a"].frame, 12)
        self.assertIn("c", img2.funcs["a"].calls)

    def test_a_sizeless_local_symbol_that_is_called_is_a_function(self):
        img = image({"a": [("push", "{lr}"), ("bl", "<f>")], "f": [("sub", "sp, #8")]})
        sym = dict(img.symbols)
        sym["f"] = (sym["f"][0], 0, "t")
        img2 = sb.Image(sym, img.insns, {})
        self.assertIn("f", img2.funcs)
        self.assertEqual(analyse(img2, {}).depth("a")[0], 12)

    def test_a_function_runs_on_to_the_next_whatever_its_size(self):
        # ThreadX's PendSV_Handler is given a size of 2 bytes, and its code goes on.
        img = image({"h": [("push", "{r0, lr}"), ("bl", "<c>")], "c": [("bx", "lr")]})
        sym = dict(img.symbols)
        sym["h"] = (sym["h"][0], 2, "T")
        img2 = sb.Image(sym, img.insns, {})
        self.assertIn("c", img2.funcs["h"].calls)
        self.assertFalse(img2.outside)

    def test_a_branch_into_another_functions_middle_counts_all_of_it(self):
        # libgcc's soft-float entry points jump into __adddf3's shared tail.
        img = image({"a": [("push", "{lr}"), ("b.n", "<b>")],
                     "b": [("push", "{r4, lr}"), ("sub", "sp, #32"), ("bx", "lr")]})
        b = img.funcs["b"].addr
        insns = [(ad, m, (f"{b + 4:x} <b+0x4>" if m == "b.n" else o), p) for ad, m, o, p in img.insns]
        img2 = sb.Image(img.symbols, insns, {})
        self.assertIn("b", img2.funcs["a"].calls)
        self.assertEqual(analyse(img2, {}).depth("a")[0], 4 + 8 + 32)

    def test_a_call_into_no_function_is_reported(self):
        img = image({"a": [("push", "{lr}"), ("bl", "<a>")]})
        insns = [(ad, m, ("9999000 <somewhere>" if m == "bl" else o), p) for ad, m, o, p in img.insns]
        self.assertTrue(sb.Image(img.symbols, insns, {}).outside)

    def test_names_at_one_address_are_one_function(self):
        img = image({"Default_Handler": [("b.n", "<Default_Handler>")]})
        sym = dict(img.symbols)
        sym["ADC1_IRQHandler"] = (sym["Default_Handler"][0], sym["Default_Handler"][1], "W")
        img2 = sb.Image(sym, img.insns, {})
        self.assertEqual(img2.alias["ADC1_IRQHandler"], "Default_Handler")
        self.assertEqual(list(img2.funcs), ["Default_Handler"])


class Roots(unittest.TestCase):
    def table(self, **kw) -> dict:
        t = {"margin": 0.0, "thread_overhead": {"exception_frame": 100, "context_save": 50},
             "thread": [{"name": "t", "entry": "entry", "stack": 1000}], "main_stack": {"roots": ["reset"]},
             "handlers": {}}
        t.update(kw)
        return t

    def test_a_thread_holds_its_chain_and_what_the_core_and_kernel_push(self):
        img = image({"reset": [("bx", "lr")], "entry": [("sub", "sp, #200")]},
                    extra={"_Min_Stack_Size": (4096, 0, "A")})
        rows = analyse(img, self.table()).run()
        self.assertEqual(rows[0]["bound"], 200 + 100 + 50)

    def test_the_shell_lies_under_the_entry_and_its_own_calls_count(self):
        img = image({"reset": [("bx", "lr")], "shell": [("push", "{r4, lr}"), ("blx", "r3"), ("bl", "<after>")],
                     "entry": [("sub", "sp, #20")], "after": [("sub", "sp, #300")]},
                    extra={"_Min_Stack_Size": (4096, 0, "A")})
        t = self.table(indirect={"shell": []})
        t["thread_overhead"]["shell"] = "shell"
        rows = analyse(img, t).run()
        self.assertEqual(rows[0]["bound"], 8 + 300 + 150)

    def test_a_bound_over_its_stack_fails(self):
        img = image({"reset": [("bx", "lr")], "entry": [("sub", "sp, #2000")]},
                    extra={"_Min_Stack_Size": (4096, 0, "A")})
        an = analyse(img, self.table())
        an.run()
        self.assertTrue(any("exceeds" in p for p in an.problems))

    def test_the_main_stack_nests_one_handler_per_priority_level(self):
        img = image({"reset": [("sub", "sp, #10")], "entry": [("bx", "lr")],
                     "h1": [("sub", "sp, #20")], "h2": [("sub", "sp, #30")], "h3": [("sub", "sp, #40")]},
                    extra={"_Min_Stack_Size": (4096, 0, "A")})
        an = analyse(img, self.table(handlers={"h1": 7, "h2": 7, "h3": 12}))
        an.vectors = lambda: ["reset", "h1", "h2", "h3"]
        rows = an.run()
        # h1 and h2 share a level, so only the deeper of them; each level adds a frame of 104.
        self.assertEqual(rows[-1]["bound"], 10 + (30 + 104) + (40 + 104))

    def test_an_address_taken_function_must_be_accounted_for(self):
        img = image({"reset": [("bx", "lr")], "entry": [("bx", "lr")], "cb": [("bx", "lr")]},
                    extra={"_Min_Stack_Size": (4096, 0, "A")})
        cb = img.funcs["cb"].addr | 1
        an = sb.Analysis(img, self.table(), {cb})
        an.run()
        self.assertTrue(any("cb's address is taken" in p for p in an.problems))
        an = sb.Analysis(img, self.table(unreached={"cb": "why"}), {cb})
        an.run()
        self.assertFalse(any("cb" in p for p in an.problems))


class Tables(unittest.TestCase):
    """The tables' handler priorities are the ones tools/hil/checks.py asserts on the board."""

    NAMES = {"MemManage": "MemManage_Handler", "BusFault": "BusFault_Handler",
             "UsageFault": "UsageFault_Handler", "SVCall": "SVC_Handler", "PendSV": "PendSV_Handler",
             "SysTick": "SysTick_Handler", "ETH": "ETH_IRQHandler", "USART3": "USART3_IRQHandler",
             "GPDMA1_Ch0": "GPDMA1_Channel0_IRQHandler"}

    @staticmethod
    def expected(name: str) -> dict:
        tree = ast.parse((HERE.parent / "hil" / "checks.py").read_text())
        for node in tree.body:
            if isinstance(node, ast.Assign) and any(getattr(t, "id", "") == name for t in node.targets):
                return ast.literal_eval(node.value)
        raise AssertionError(f"{name} is not in tools/hil/checks.py")

    def check(self, table: str, expected: str):
        with open(HERE / table, "rb") as f:
            handlers = tomllib.load(f)["handlers"]
        for osinfo_name, prio in self.expected(expected).items():
            h = self.NAMES[osinfo_name]
            if h in handlers:
                self.assertEqual(handlers[h], prio, f"{table}: {h}")

    def test_threadx(self):
        self.check("threadx.toml", "EXPECTED_IRQ_PRIORITIES_THREADX")

    def test_freertos(self):
        self.check("freertos.toml", "EXPECTED_IRQ_PRIORITIES_FREERTOS")


if __name__ == "__main__":
    unittest.main()
