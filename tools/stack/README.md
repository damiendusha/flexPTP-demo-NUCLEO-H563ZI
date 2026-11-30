# Static stack bounds

A worst-case stack depth for every thread of each firmware, and for the main stack, read from
the linked image and set against the stack each one is given. Phase 7 of
[`docs/static_analysis_plan.md`](../../docs/static_analysis_plan.md).

```bash
bazel test //tools/stack:all                      # fastbuild images, and the tool's own tests
bazel test --config=opt //tools/stack:threadx_test //tools/stack:freertos_test
```

The CI Build jobs run it on the `dbg` and `opt` images, the Tests job on fastbuild. Inlining
moves frames between functions, so each configuration is bounded on its own. Nothing in the
firmware changes for it.

## What it does

`stack_bound.py` disassembles the image with the toolchain's own `objdump` and reads its symbols
with `nm`:

| | |
|---|---|
| **frames** | each function's, from its own instructions: every `push`, `vpush`, `sub sp, #n` and pre-indexed store to `sp`, added up, a conditional one as if it always ran. Added up rather than followed, so a function with two epilogues or a shrink-wrapped prologue is never under-counted. The words that might be function pointers are read from the image's allocated sections only, so a `dbg` image's DWARF does not count |
| **calls** | `bl` and `blx` to an address, and `b` into another function: a tail call, or a jump into its middle, which counts as a call to all of it -- libgcc's soft-float entry points jump into `__adddf3`'s shared tail. A switch's jump table (`adr`, then `ldr pc, [rX, rY, lsl #2]`) is a branch within the function |
| **indirect calls** | `blx rN`, `bx rN`, a load into `pc`: resolved through the table, which lists for each function that makes one every function it can reach that way |
| **threads** | each thread's entry, from the table, with its stack. On top of its deepest chain a thread's stack holds what the core pushes when an interrupt arrives (108 bytes, with the FPU's lazily stacked registers) and what PendSV saves there to switch it out (100 bytes on ThreadX, 104 on FreeRTOS). ThreadX starts every thread in `_tx_thread_shell_entry`, which lies under the entry and goes on after it returns |
| **the main stack** | the reset path, and then every interrupt handler that can be active at once: the deepest at each priority level, each with an exception frame, since a handler preempts only a lower priority. Its size is the image's `_Min_Stack_Size` |

It covers everything in the image, vendored code and newlib included, because it reads the image
rather than the sources. Hand-written assembly is read as it is: a code symbol without a size
starts a function if it is global, called with `bl` or has its address taken, and otherwise is a
label inside the one before it. Every function runs on to the next one, whatever its size says;
ThreadX's Cortex-M33 port gives `PendSV_Handler` 2 bytes.

## What it fails on

- a bound, plus the table's margin (10%), over its stack;
- an indirect call in a function the table does not resolve;
- recursion the table does not bound;
- a stack moved by a run-time amount (`alloca`, a variable-length array);
- a function whose address is taken that the table does not account for: as a thread entry, a
  handler, an indirect call's target, or `[unreached]` with a reason;
- an instruction that moves `sp` or branches in no function at all, or a call into none.

A table name the image does not have is noted, not failed: one table serves the fastbuild, `dbg`
and `opt` images, and what each inlines away differs.

## Reading the result

```text
stack                     bound   size   free   deepest chain
cli                        2016   2560    544   _tx_thread_shell_entry > task_cli > process_cli_line > ...
```

The chain is the deepest path, with each step a function; `--report`, which the tests pass,
prints all of it. The bound is an upper bound, and a pessimistic one. It is per function, not per
path: a function that calls through a pointer is taken to call every target the table lists, and
every target to take its deepest path. So the CLI's deepest chain leaves a multicast group
through the network driver, and the driver is counted at its deepest, which is its
initialisation path. On the board, after S8, every thread's measured use is under its bound;
see the plan.

## Keeping the table

`threadx.toml` and `freertos.toml`, one per firmware. Each section says what it holds:

| Section | |
|---|---|
| `margin` | kept free over every bound, as a fraction of the stack |
| `[thread_overhead]` | the exception frame and the context save on a thread's stack, and the thread shell, if any |
| `[[thread]]` | every thread: its name, its entry and its configured stack in bytes, with where that size is set |
| `[main_stack]` | the reset path's roots |
| `[handlers]` | every handler the vector table points at, with its priority. `test_stack_bound.py` checks these against the ones `tools/hil/checks.py`'s `irq_prio` asserts on the board |
| `[groups]` | sets of targets, named once and used as `@name`. `@init_array` and `@fini_array` are read from the image |
| `[indirect]` | for each function that calls through a pointer, every function it can reach that way. A key matches the function and its `.part`/`.constprop` clones. An empty list is a claim that every pointer it calls through is NULL in this firmware, and the comment says which |
| `[recursion]` | `caller = "callee"`: that call is made at most once on any chain. The comment says why |
| `[unreached]` | address-taken functions no indirect call reaches, each with why |

The table is a set of claims, and the bound is as sound as they are. What makes it hard to get
wrong without noticing: a new indirect call fails the test until it is resolved, and so does a
new address-taken function, so neither can be added without a line here. A target missing from
a list that is already there is the one mistake the tool cannot see, which is what review of the
table is for.

When it fails:

- **an indirect call the table does not resolve.** Find the pointer the function calls through in
  its source, and every function that can be stored in it, and list them. `objdump -d
  --disassemble=FUNC` shows the call; the load before it says which field.
- **an address-taken function not accounted for.** Find who stores its address and who calls
  through that pointer. Add it to that caller's targets, or to `[unreached]` with the reason.
- **recursion.** Bound it in `[recursion]` with the reason it stops, or change the code.
- **a bound over its stack.** Read the chain. If it is real, raise the stack, in the source
  the `[[thread]]` entry names, and the entry with it. If it is the pessimism above, it is real
  as far as this tool can tell.

## What it cannot see

- **Paths are not pruned.** A call made only in a context where it does nothing -- `MSG()`
  refuses to print in an interrupt (F68), but is counted in the ETH handler's chain -- counts in
  full.
- **What happens before a kernel starts.** FreeRTOS masks interrupts from `main()`'s first kernel
  call and resets MSP when it starts the first task; the main stack's bound assumes neither, and
  nests every level on the reset path.
- **Stack the C code never sees** is counted only where the table says what it is: the core's
  exception frame, and the kernel's context save, both read from the port's assembly. What a
  handler written in assembly pushes on its own stack is its frame, like any other function's.
- **The table's own correctness**, as above.
