/* The console as the firmware has it -- lib/cli/cli.c, its input FIFO, and flexPTP's commands
 * registered on it -- driven from a fuzz input, on the host.
 *
 * Same idiom as the ThreadX tests' cli_uut.c: cli.c is included verbatim, after the few things it
 * reaches outside itself, which is also what exposes get_line(), process_cli_line() and the file
 * statics a fresh start must clear. Unlike that one, the RTOS is stubbed rather than real: a fuzz
 * target runs millions of inputs in one process, which a kernel's threads and signals would not
 * survive, and nothing here needs a second thread. The CLI thread is the only thread; the UART
 * interrupt is the only other actor, and it acts at exactly one moment -- when the CLI thread
 * would block waiting for input, the stub delivers the next bytes of the fuzz input as the
 * interrupt would (serial_io_rx_callback()), and when there are none left the input is over.
 *
 * flexPTP runs OS-less with its CLI hooks bound to this CLI (console/flexptp_options.h), so its
 * command handlers -- the number parsing behind `ptp period`, `ptp domain`, `ptp addend` and the
 * rest -- see whatever the line editor makes of the input, and the engine runs a few heartbeats
 * after each line, so that what a command changes is acted on.
 */
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cmsis_os2.h>
#include <standard_output/serial_io.h> // serial_io_rx_callback(), defined in cli.c below

#include "console_uut.h"
#include "fake_port.h"
#include <flexptp/ptp_core.h>
#include <flexptp/task_ptp.h>

/* The host shim's PRIMASK and IPSR, which blocking_fifo.c's critical section and its ISR test
   read. IPSR is the interrupt's while the stub delivers input, as on the board. */
uint32_t host_primask = 0U;
uint32_t host_fake_ipsr = 0U;

/* ---- the console's output: formatted, as the firmware's backend would, and dropped -------- */

void MSG(const char *format, ...) {
    char line[512];
    va_list ap;
    va_start(ap, format);
    (void)vsnprintf(line, sizeof(line), format, ap);
    va_end(ap);
}

void MSGchar(char c) { (void)c; }
void MSGraw(const char *str) { (void)strlen(str); }
void MSG_init(void) {}

/* ---- CMSIS-RTOS2, one thread's worth --------------------------------------------------------- */

typedef struct {
    bool used;
    uint32_t max;
    uint32_t count;
} StubSemaphore;

static StubSemaphore s_sems[8];
static int s_mutex_token;

static const uint8_t *s_in;     // the input not yet typed
static size_t s_in_left;
static size_t s_chunk;          // bytes per receive interrupt
static jmp_buf s_end_of_input;

osSemaphoreId_t osSemaphoreNew(uint32_t max_count, uint32_t initial_count, const osSemaphoreAttr_t *attr) {
    (void)attr;
    for (size_t i = 0; i < sizeof(s_sems) / sizeof(s_sems[0]); i++) {
        if (!s_sems[i].used) {
            s_sems[i] = (StubSemaphore){true, max_count, initial_count};
            return &s_sems[i];
        }
    }
    return NULL;
}

osStatus_t osSemaphoreDelete(osSemaphoreId_t id) {
    ((StubSemaphore *)id)->used = false;
    return osOK;
}

osStatus_t osSemaphoreRelease(osSemaphoreId_t id) {
    StubSemaphore *s = (StubSemaphore *)id;
    if (s->count >= s->max) {
        return osErrorResource;
    }
    s->count++;
    return osOK;
}

/* The UART's receive interrupt: the next few bytes of the input, as typed. */
static bool type_more(void) {
    if (s_in_left == 0U) {
        return false;
    }
    const size_t n = (s_in_left < s_chunk) ? s_in_left : s_chunk;
    host_fake_ipsr = 53U; // USART3's IRQ, so bfifo_push() takes the ISR path, as it does on the board
    serial_io_rx_callback(s_in, (uint32_t)n);
    host_fake_ipsr = 0U;
    s_in += n;
    s_in_left -= n;
    return true;
}

osStatus_t osSemaphoreAcquire(osSemaphoreId_t id, uint32_t timeout) {
    StubSemaphore *s = (StubSemaphore *)id;
    while (s->count == 0U) {
        if (timeout == 0U) {
            return osErrorResource;
        }
        /* The CLI thread would block. Nothing else runs but the receive interrupt, so either it
           delivers more input or the CLI waits for ever, and the input is over. */
        if (!type_more()) {
            longjmp(s_end_of_input, 1);
        }
    }
    s->count--;
    return osOK;
}

osMutexId_t osMutexNew(const osMutexAttr_t *attr) {
    (void)attr;
    return &s_mutex_token;
}

osStatus_t osMutexAcquire(osMutexId_t id, uint32_t timeout) {
    (void)id;
    (void)timeout;
    return osOK;
}

osStatus_t osMutexRelease(osMutexId_t id) {
    (void)id;
    return osOK;
}

osThreadId_t osThreadNew(osThreadFunc_t func, void *argument, const osThreadAttr_t *attr) {
    (void)func;
    (void)argument;
    (void)attr;
    return (osThreadId_t)&s_mutex_token; // the CLI thread is the harness's own
}

/* ---- the unit under test ------------------------------------------------------------------- */

// NOLINTNEXTLINE(bugprone-suspicious-include): the unit under test, included whole so its statics are reachable
#include "cli/cli.c"

/* ---- a session ----------------------------------------------------------------------------- */

#define HEARTBEAT_NS ((int64_t)PTP_HEARTBEAT_TICKRATE_MS * 1000000LL)

int console_uut_commands(void) { return sCliCmdCnt; }

static void reset_cli(void) {
    memset(spCliCmds, 0, sizeof(spCliCmds));
    sCliCmdCnt = 0;
    sCmdsTidy = false;
    memset(&sInputFifo, 0, sizeof(sInputFifo));
    sInitialized = false;
    modifyMtx = NULL;
    sHelpPadding = 0;
    memset(sppCmdHistStk, 0, sizeof(sppCmdHistStk));
    sHistStkLevel = 0;
    memset(sLineBuf, 0, sizeof(sLineBuf));
    memset(s_sems, 0, sizeof(s_sems));
    host_primask = 0U;
    host_fake_ipsr = 0U;

    cli_init();
    sInitialized = true; // what task_cli() does first, which the harness stands in for
}

void console_uut_run(const uint8_t *data, size_t size) {
    /* flexPTP's settings survive unregistering, as the firmware relies on; here they would pass
       from one input to the next. As the engine target does: the core state the process began
       with. */
    static bool have_pristine;
    static PtpCoreState pristine;
    if (!have_pristine) {
        pristine = gPtpCoreState;
        have_pristine = true;
    }

    reset_cli();
    gPtpCoreState = pristine;
    fake_reset();
    if (!reg_task_ptp()) {
        abort();
    }
    task_ptp();
    const int registered = sCliCmdCnt;
    if (registered == 0) {
        abort(); // flexPTP registered no commands: the hooks are not wired
    }

    // The first byte is how many bytes each receive interrupt delivers: 1 to 16.
    s_chunk = (size > 0U) ? (size_t)(1U + (data[0] % 16U)) : 1U;
    s_in = (size > 0U) ? data + 1 : data;
    s_in_left = (size > 0U) ? size - 1U : 0U;

    if (setjmp(s_end_of_input) == 0) {
        for (;;) { // task_cli()'s loop, with the engine's heartbeats between lines
            size_t len = 0;
            get_line(sLineBuf, &len);
            process_cli_line(sLineBuf);
            for (int i = 0; i < 3; i++) {
                fake_advance_ns(HEARTBEAT_NS);
                ptp_heartbeat_tmr_cb();
                task_ptp();
            }
        }
    }

    // Stopping flexPTP must remove exactly the commands it registered, by their handles (U16).
    unreg_task_ptp();
    if (sCliCmdCnt != 0U) {
        (void)fprintf(stderr, "console_uut: %u CLI commands left after flexPTP stopped\n", (unsigned)sCliCmdCnt);
        abort();
    }
}
