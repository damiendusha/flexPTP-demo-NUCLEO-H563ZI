/* The two symbols -fstack-protector-strong compiles references to, for the checked image (phase 7
 * of docs/static_analysis_plan.md, `--config=checked`). Linked into every image, and dropped by
 * --gc-sections from any image that does not reference them.
 *
 * newlib has its own, and its __stack_chk_fail() reports through write(2), which goes nowhere in
 * this firmware (see assert.c beside this file) before abort() ends in a silent loop. These report
 * through the panic channel, as the faults, the heap and assert() do, and halt.
 */
#include <cmsis_compiler.h> // __disable_irq
#include <stdint.h>

#include "standard_output/serial_io.h"

/* The canary. Constant, and in flash: it exists to catch a write past a local buffer, not to
 * resist an attacker, and a value in flash is valid before .data is copied and cannot itself be
 * overwritten. The NUL, LF, 0xFF and CR bytes make it a terminator canary, which a runaway string
 * copy cannot write back unchanged. */
const uintptr_t __stack_chk_guard = 0x000AFF0DU;

void __stack_chk_fail(void) __attribute__((noreturn, no_stack_protector));

static void panic_write_hex32(uint32_t value) {
    static const char digits[] = "0123456789abcdef";
    char buf[11];
    buf[0] = '0';
    buf[1] = 'x';
    for (unsigned int i = 0U; i < 8U; i++) {
        buf[2U + i] = digits[(value >> (28U - (4U * i))) & 0xFU];
    }
    buf[10] = '\0';
    serial_io_panic_write(buf);
}

/* Called from the epilogue of the function whose canary was overwritten, so the return address is
 * in that function: addr2line gives the line.
 *
 * Interrupts off first. This runs in a thread, and the first probe of it, on the board, did not:
 * the console's DMA and its thread carried on beside the polled write, and the report came out
 * chopped into the output of the command that overflowed. */
void __stack_chk_fail(void) {
    __disable_irq();
    const uintptr_t caller = (uintptr_t)__builtin_return_address(0) & ~(uintptr_t)1U;
    serial_io_panic_write("\n\n*** FATAL: stack smashing detected -- a write past a local buffer\n"
                          "  in the function at ");
    panic_write_hex32((uint32_t)caller);
    serial_io_panic_write(": addr2line -e <elf> <address> gives the line.\nHalted.\n");
    for (;;) {
    }
}
