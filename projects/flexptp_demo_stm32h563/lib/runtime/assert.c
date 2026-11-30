/* newlib's assert(), replaced.
 *
 * Every assert newlib's own code can reach in this firmware is its big-integer arithmetic checking
 * an allocation (mprec.c, behind strtod() and the float printers). newlib's handler reports
 * through fiprintf(stderr, ...), and on an unbuffered stream that puts a 1 KB buffer on the stack
 * -- __sbprintf()'s frame is 1 160 bytes -- before it prints a word. Then there is nothing to
 * print to: _write() calls __io_putchar(), which neither firmware defines, so the message would go
 * nowhere and abort() would end in _exit()'s loop. A stack overflow and then silence, on a CLI
 * thread with 2 KB. The static stack bound found it (phase 7 of docs/static_analysis_plan.md).
 *
 * The allocation cannot actually fail today -- _sbrk() halts with a report rather than return
 * NULL (sysmem.c) -- so this is the path taken if that ever changes. It reports through the panic
 * channel, as the heap and the fault handlers do, and halts.
 */
#include <assert.h>
#include <cmsis_compiler.h> // __disable_irq
#include <stddef.h>

#include "standard_output/serial_io.h"

static void panic_write_dec(int value) {
    char buf[12];
    char *p = &buf[sizeof buf - 1U];
    *p = '\0';
    unsigned int v = (value < 0) ? (0U - (unsigned int)value) : (unsigned int)value;
    do {
        *--p = (char)('0' + (char)(v % 10U));
        v /= 10U;
    } while (v != 0U);
    if (value < 0) {
        *--p = '-';
    }
    serial_io_panic_write(p);
}

void __assert_func(const char *file, int line, const char *func, const char *expr) {
    /* Interrupts off first, as every panic path here does: an assert fails in a thread, and with
     * interrupts on, the console's DMA and thread go on beside the polled write and chop the
     * message into whatever else was being printed. Measured exactly that way with the stack
     * protector's report, in stack_protector.c. */
    __disable_irq();
    serial_io_panic_write("\n\n*** FATAL: assertion failed: ");
    serial_io_panic_write((expr != NULL) ? expr : "?");
    serial_io_panic_write("\n  at ");
    serial_io_panic_write((file != NULL) ? file : "?");
    serial_io_panic_write(":");
    panic_write_dec(line);
    if (func != NULL) {
        serial_io_panic_write(", in ");
        serial_io_panic_write(func);
    }
    serial_io_panic_write("\nHalted.\n");
    for (;;) {
    }
}
