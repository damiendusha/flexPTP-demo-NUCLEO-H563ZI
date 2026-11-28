#include "cmds.h"

#include <inttypes.h>
#include <string.h>

#include "tx_api.h"
/* The created-thread list lives in ThreadX's internal header, not tx_api.h. Included for the
   thread enumeration in osinfo below -- the same header the CMSIS-RTOS2 wrapper includes for
   the same reason. */
#include "tx_thread.h"
#include "tx_timer.h"

#include <cmsis_os2.h>

#include "cli/cli.h"
#include "runtime/runtime_info.h"
#include "standard_output/serial_io.h"
#include "standard_output/standard_output.h"

/* `ethinfo` reports the NetX Duo driver's counters, so the command exists only when that
   driver does. flexPTP's own state below is stack-agnostic and always reported. */
#ifdef ETH_NETXDUO
#include "eth/eth_drv_netxduo.h"
#include "ptp/nsd_netxduo.h"
#include "ptp/ptp_tx_timestamp.h"
#endif
#include "flexptp/clock_utils.h"
#include "flexptp/config.h"
#include "flexptp/stats.h"
#include "flexptp/event.h"
#include "flexptp/ptp_core.h"
#include "flexptp/ptp_types.h"
#include "flexptp/task_ptp.h"

/* Defined in main.c alongside flexptp_user_event_cb(). */
extern uint32_t flexptp_uev_count(unsigned uev);

// ---------------------------------

/* The CMSIS-RTOS2 wrapper's two byte pools. It declares them extern in cmsis_os2.c and does
   not export a header for them, so they are re-declared here rather than duplicated. */
extern TX_BYTE_POOL HeapBytePool;
extern TX_BYTE_POOL StackBytePool;

static void report_byte_pool(const char *label, TX_BYTE_POOL *pool) {
    ULONG available = 0, fragments = 0;
    if (tx_byte_pool_info_get(pool, TX_NULL, &available, &fragments,
                              TX_NULL, TX_NULL, TX_NULL) == TX_SUCCESS) {
        MSG("  %s: %u bytes free in %u fragments\n", label,
            (unsigned)available, (unsigned)fragments);
    } else {
        MSG("  %s: unavailable\n", label);
    }
}

CMD_FUNCTION(os_info) {
    MSG("OS: ThreadX\nKernel version: %u.%u.%u\n",
        THREADX_MAJOR_VERSION, THREADX_MINOR_VERSION, THREADX_PATCH_VERSION);

    /* Two pools, not one heap. Thread stacks come from StackBytePool and every other object
       -- queues, mutexes, event flags, control blocks -- from HeapBytePool, so a shortage in
       one says nothing about the other. Reported separately for that reason; this is the
       figure to raise RTOS2_BYTE_POOL_*_SIZE against. */
    MSG("Free OS memory:\n");
    report_byte_pool("stacks", &StackBytePool);
    report_byte_pool("objects", &HeapBytePool);

    /* The newlib heap is a third allocator and it used to be invisible. It is small, it is
       hard-bounded against the byte pools above it (NX-03), and `atof()` in the servo and PPS
       CLI commands is what puts anything in it -- so the peak is the number that says whether
       the bound is comfortable or marginal. */
    {
        uint32_t peak = 0, size = 0;
        sysmem_heap_usage(&peak, &size);
        MSG("  C heap: %u of %u bytes used (peak)\n", (unsigned)peak, (unsigned)size);
    }

    /* Enumerate the threads.
     *
     * Worth having, and new in S3: the port changes both the priority scale and the thread
     * set, docs/architecture.md carries a table of both, and until now the only way to check
     * that table was a debugger. ThreadX keeps its threads on a circular list from
     * _tx_thread_created_ptr, which is what tx_thread_info_get() reads.
     *
     * Priorities are printed on BOTH scales because they are inverted between them: ThreadX
     * counts 0 as most urgent, CMSIS-RTOS2 counts 56 (osPriorityISR) as most urgent, and the
     * wrapper maps one to the other as tx = osPriorityISR - cmsis. Printing only one guarantees
     * somebody misreads it against the other. */
    MSG("Threads:\n");
    TX_THREAD *thread = _tx_thread_created_ptr;
    for (ULONG i = 0; (i < _tx_thread_created_count) && (thread != TX_NULL); i++) {
        CHAR *name = TX_NULL;
        UINT state = 0;
        ULONG run_count = 0;
        UINT priority = 0;
        if (tx_thread_info_get(thread, &name, &state, &run_count, &priority,
                               TX_NULL, TX_NULL, TX_NULL, TX_NULL) == TX_SUCCESS) {
            /* Plain %s and %u only.
             *
             * embfmt's pfn_string() is `string_copy(outbuf, va_arg(char *), free_space)` --
             * no width, no left-justify, and no NULL guard. A "%-10s" is not merely ignored:
             * the flag desynchronises the argument walk and the next %s dereferences whatever
             * it picks up, which on this board was a precise BusFault at address 0. Same
             * family as F60 and F66. Column alignment is not worth a fault. */
            MSG("  %s pri=%u (cmsis %u) state=%u runs=%u\n",
                (name != TX_NULL) ? name : "<unnamed>",
                (unsigned)priority, (unsigned)(osPriorityISR - (int)priority),
                (unsigned)state, (unsigned)run_count);
        }
        thread = thread->tx_thread_created_next;
    }

    /* Enumerate the application timers, the same way as the threads above. osTimerNew() with a
       NULL attr gives ThreadX a NULL name, so they are identified by their period. */
    MSG("Timers:\n");
    TX_TIMER *timer = _tx_timer_created_ptr;
    for (ULONG i = 0; (i < _tx_timer_created_count) && (timer != TX_NULL); i++) {
        CHAR *tname = TX_NULL;
        UINT active = 0;
        ULONG remaining = 0, reschedule = 0;
        if (tx_timer_info_get(timer, &tname, &active, &remaining, &reschedule,
                              TX_NULL) == TX_SUCCESS) {
            MSG("  %s active=%u remaining=%u reschedule=%u\n",
                (tname != TX_NULL) ? tname : "<unnamed>",
                (unsigned)active, (unsigned)remaining, (unsigned)reschedule);
        }
        timer = timer->tx_timer_created_next;
    }

    /* Interrupt priorities, read back out of the registers.
     *
     * The same argument as the thread enumeration above, and for the same reason: this
     * firmware has an interrupt priority table in docs/architecture.md, two of its six rows
     * were wrong, and nothing checked it (finding NX-04). The values are not where you would
     * guess either -- HAL_Init() sets SysTick from TICK_INT_PRIORITY and then
     * tx_initialize_low_level.S overrides it, so the header that looks like the setting is
     * not the setting.
     *
     * Printed as the priority NUMBER, i.e. the register byte shifted down by
     * (8 - __NVIC_PRIO_BITS), which is what NVIC_SetPriority takes and what the table quotes.
     * Asserted by the irq_prio check in tools/hil/. */
    MSG("Interrupt priorities:\n");
    {
        static const struct {
            IRQn_Type irq;
            const char *name;
        } kIrqs[] = {
            {MemoryManagement_IRQn, "MemManage"}, {BusFault_IRQn, "BusFault"},
            {UsageFault_IRQn, "UsageFault"},      {SVCall_IRQn, "SVCall"},
            {PendSV_IRQn, "PendSV"},              {SysTick_IRQn, "SysTick"},
            {ETH_IRQn, "ETH"},                    {USART3_IRQn, "USART3"},
            {GPDMA1_Channel0_IRQn, "GPDMA1_Ch0"},
        };

        for (unsigned i = 0; i < (sizeof(kIrqs) / sizeof(kIrqs[0])); i++) {
            MSG("  %s pri=%u\n", kIrqs[i].name, (unsigned)NVIC_GetPriority(kIrqs[i].irq));
        }
    }

    /* %lu, for the unsigned long it is. This line once had to cast to unsigned and print %u:
       embfmt read 'l' as 64 bits and printed "C++867591983928594" for 202002. Fixed by
       patches/embfmt/0002-long-is-long.patch, and the cpp_ctor check on the bench asserts the
       number, so the patch is proved where long is 32-bit, which the host cannot do. */
    MSG("C++ static init: %s (C++%lu)\n", cpp_static_init_status(), cpp_standard());

    report_build_id();

    // Console output attempted from interrupt context is discarded rather than printed (N6).
    // Report the count so that loss is visible instead of assumed to be zero.
    uint32_t isrDrops = serial_io_isr_drop_count();
    if (isrDrops > 0U) {
        MSG("Console messages dropped in ISR context: %" PRIu32 "\n", isrDrops);
    }

    return 0;
}

/* flexPTP core state, appended to `ethinfo`.
 *
 * The NSD counters stop at ptp_receive_enqueue(); everything past that point is inside the
 * library and was, until now, invisible from the console. These figures span the gap:
 *
 *   ticks       -- S.ticks, incremented once per PTP_CEV_HEARTBEAT processed by task_ptp().
 *                  Zero or barely moving means the heartbeat event path is broken, and the
 *                  BMCA FSM cannot advance out of INITIALIZING no matter what arrives.
 *   bmca        -- the FSM state and how many heartbeats it has sat in it.
 *   ann recved  -- PTP_UEV_ANNOUNCE_RECVED, dispatched on the last line of the Announce branch
 *                  of ptp_process_packet(). Against `nsd: enqueued` it says whether packets
 *                  are reaching the core at all.
 *   master      -- the identity BMCA has settled on, 0 while none is selected. */
static const char *const BMCA_STATE_NAME[] = {
    "INITIALIZING", "LISTENING", "PRE_MASTER", "MASTER", "SLAVE",
    "PASSIVE", "UNCALIBRATED", "FAULTY", "DISABLED"};

static void ptp_core_report(void) {
    if (!is_flexPTP_operating()) {
        MSG("flexPTP: not running\n");
        return;
    }

    const PtpCoreState *s = &gPtpCoreState;
    unsigned state = (unsigned)s->bmca.state;

    MSG("flexPTP core:\n");
    MSG("  ticks: %u (heartbeat events processed)\n", (unsigned)ptp_get_tick());
    MSG("  bmca: %s (%u), stateDuration %u, masterTOCntr %u\n",
        (state < (sizeof(BMCA_STATE_NAME) / sizeof(BMCA_STATE_NAME[0]))) ? BMCA_STATE_NAME[state] : "?",
        state, (unsigned)s->bmca.stateDuration, (unsigned)s->bmca.masterTOCntr);

    /* flexPTP's own helper, not a %-conversion: the identity is 64-bit and embfmt has no
       64-bit conversion -- printing it as two %u halves yields a number that is not the
       value. Same family of trap as F60/F66. */
    MSG("  master: ");
    ptp_print_clock_identity(s->bmca.masterProps.grandmasterClockIdentity);
    MSG(" (announce recved %u, sync recved %u, delresp recved %u)\n",
        (unsigned)flexptp_uev_count(PTP_UEV_ANNOUNCE_RECVED),
        (unsigned)flexptp_uev_count(PTP_UEV_SYNC_RECVED),
        (unsigned)flexptp_uev_count(PTP_UEV_DELAY_RESP_RECVED));
    MSG("  uev: reset-done %u, bmca-changed %u, queue-error %u\n",
        (unsigned)flexptp_uev_count(PTP_UEV_RESET_DONE),
        (unsigned)flexptp_uev_count(PTP_UEV_BMCA_STATE_CHANGED),
        (unsigned)flexptp_uev_count(PTP_UEV_QUEUE_ERROR));
}

/* A terse, stable, machine-readable dump of the same figures `ethinfo` prints as prose.
 *
 * WHY BOTH
 *
 * tools/hil/ regex-parses the human output, and checks.py already records what that costs:
 * "An earlier version used \\S+ and silently miscounted". Every edit to a MSG() format string
 * is a potential silent breakage of a hardware check -- and a check that quietly stops
 * asserting is the failure mode this project spends the most effort avoiding (finding GI-02).
 *
 * So the prose stays for humans and this exists for the harness: one `key=value` per line, no
 * colour, no alignment, no prose. The contract is the key names.
 */
CMD_FUNCTION(eth_stats) {
    MSG("BEGIN ethstat\n");

#ifdef ETH_NETXDUO
    {
        uint32_t deferred = 0, strayCtx = 0, strayTsa = 0;
        ETHHW_GetRxCtxCounters(&deferred, &strayCtx, &strayTsa);
        MSG("rx.ts_deferred=%u\n", (unsigned)deferred);
        /* The sum stays, because the harness and the saved baselines name it. The two
           components are what say which anomaly fired -- only strayTsa costs a timestamp. */
        MSG("rx.ts_stray=%u\n", (unsigned)(strayCtx + strayTsa));
        MSG("rx.ts_stray_ctx=%u\n", (unsigned)strayCtx);
        MSG("rx.ts_stray_tsa=%u\n", (unsigned)strayTsa);
    }
    {
        uint32_t notify = 0, packets = 0, enqueued = 0, tx = 0;
        ptp_nsd_stats(&notify, &packets, &enqueued, &tx);
        MSG("nsd.notify=%u\n", (unsigned)notify);
        MSG("nsd.packets=%u\n", (unsigned)packets);
        MSG("nsd.enqueued=%u\n", (unsigned)enqueued);
        MSG("nsd.tx_requested=%u\n", (unsigned)tx);
    }
    {
        uint32_t runts = 0, chained = 0;
        ptp_nsd_reject_stats(&runts, &chained);
        MSG("nsd.runt=%u\n", (unsigned)runts);
        MSG("nsd.chained=%u\n", (unsigned)chained);
    }
    {
        uint32_t posted = 0, delivered = 0, dropped = 0;
        ptp_tx_timestamp_stats(&posted, &delivered, &dropped);
        MSG("ptpts.posted=%u\n", (unsigned)posted);
        MSG("ptpts.delivered=%u\n", (unsigned)delivered);
        MSG("ptpts.dropped=%u\n", (unsigned)dropped);
    }
    eth_drv_stats_kv();
#endif

    {
        uint32_t peak = 0, size = 0;
        sysmem_heap_usage(&peak, &size);
        MSG("heap.peak=%u\n", (unsigned)peak);
        MSG("heap.size=%u\n", (unsigned)size);
    }

    MSG("ptp.running=%u\n", (unsigned)(is_flexPTP_operating() ? 1U : 0U));
    if (is_flexPTP_operating()) {
        MSG("ptp.bmca=%u\n", (unsigned)gPtpCoreState.bmca.state);
        MSG("ptp.ticks=%u\n", (unsigned)ptp_get_tick());
    }

    {
        /* flexPTP's own refusal counters, new in RC1.0-17 (upstream `e873105`). They are the
           point of that change: every enqueue there became non-blocking, and a drop nobody
           counts is just a quieter bug. Under a saturated link these are the numbers that say
           what the link cost -- see tools/hil/flood.py. */
        const PtpStats *st = ptp_get_stats();
        MSG("ptp.drop_rx=%u\n", (unsigned)st->drop_cntrs.rx);
        MSG("ptp.drop_tx=%u\n", (unsigned)st->drop_cntrs.tx);
        MSG("ptp.drop_txts=%u\n", (unsigned)st->drop_cntrs.txts);
    }

    MSG("END ethstat\n");
    return 0;
}

CMD_FUNCTION(eth_info) {
    /* Three layers, composed here because this is the only place entitled to see all three:
       the driver's counters, the network-stack driver's, and flexPTP's core state. */
#ifdef ETH_NETXDUO
    eth_drv_report();
    ptp_nsd_report();
    {
        uint32_t posted = 0, delivered = 0, dropped = 0;
        ptp_tx_timestamp_stats(&posted, &delivered, &dropped);
        MSG("  ptp ts: posted %u, delivered %u, dropped %u\n",
            (unsigned)posted, (unsigned)delivered, (unsigned)dropped);
    }
#else
    MSG("ETH: no NetX Duo driver in this build (ETH_STACK)\n");
#endif
    ptp_core_report();
    return 0;
}

/* `ptpcfg` -- exercise flexPTP's retained-configuration round trip.
 *
 * This board defines no PTP_CONFIG_PTR, so ptp_store_config()/ptp_load_config() have no caller
 * and the whole path is dead code on this firmware. That is exactly why it needs a hook: the
 * two defects in flexPTP's config.c mask each other, and neither is reachable from anything
 * this firmware does on its own.
 *
 *   store   capture the live logging flags into a RAM-resident PtpConfig
 *   show    print the captured logging byte
 *   load    push it back through ptp_load_config()
 *
 * A round trip must preserve every logging flag. `logid` (bit 0x80) did not survive one, and
 * once it did, the record was rejected wholesale as corrupted -- see docs/flexptp_upstream_review.md
 * finding U2. RAM-resident, not flash: the point is the encode/decode, not persistence. */
static PtpConfig s_ptpcfg;
static bool s_ptpcfg_valid;

CMD_FUNCTION(ptp_cfg) {
    if (argc < 1) {
        MSG("usage: ptpcfg {store|show|load}\n");
        return -1;
    }

    if (!strcmp(ppArgs[0], "store")) {
        ptp_store_config(&s_ptpcfg);
        s_ptpcfg_valid = true;
        MSG("ptpcfg: stored, logging=0x%02x\n", (unsigned)s_ptpcfg.logging);
    } else if (!strcmp(ppArgs[0], "show")) {
        if (!s_ptpcfg_valid) {
            MSG("ptpcfg: nothing stored\n");
            return 0;
        }
        MSG("ptpcfg: logging=0x%02x\n", (unsigned)s_ptpcfg.logging);
    } else if (!strcmp(ppArgs[0], "load")) {
        if (!s_ptpcfg_valid) {
            MSG("ptpcfg: nothing stored\n");
            return 0;
        }
        ptp_load_config(&s_ptpcfg);
        MSG("ptpcfg: loaded\n");
    } else {
        return -1;
    }
    return 0;
}

CMD_FUNCTION(start_flexptp) {
    /* `flexptp stop` -- tear flexPTP down through unreg_task_ptp(), the public way an application
     * stops PTP, which nothing in this firmware otherwise calls. It exists because that path had
     * a defect nobody here could reach: flexPTP's lwIP driver returned from its teardown with
     * lwIP's core lock still held, which stops the whole network stack, not just PTP (upstream
     * finding U9). `flexptp` with no argument starts it again, so stop/start/stop is a test. */
    if ((argc >= 1) && !strcmp(ppArgs[0], "stop")) {
        if (!is_flexPTP_operating()) {
            MSG("flexPTP is not running\n");
            return 0;
        }
        MSG("Stopping flexPTP...\n");
        unreg_task_ptp();
        MSG("flexPTP stopped\n");
        return 0;
    }

    // flexPTP renamed task_ptp_is_operating() -> is_flexPTP_operating() at a60190f
    if (!is_flexPTP_operating()) {
        MSG("Starting flexPTP...\n\n");
        reg_task_ptp();
    } else {
        MSG("Nice try, but no. :)\n"
            "flexptp is already up and running!\n");
    }

    return 0;
}

// ---------------------------------

void cmd_init() {
    cli_register_command("osinfo \t\t\tPrint OS-related information", 1, 0, os_info);
    cli_register_command("flexptp [stop] \t\t\tStart flexPTP, or stop it with `stop`", 1, 0, start_flexptp);
    cli_register_command("ethinfo \t\t\tPrint Ethernet driver state and counters", 1, 0, eth_info);
    cli_register_command("ethstat \t\t\tPrint the same counters as key=value, for tooling", 1, 0, eth_stats);
    cli_register_command("ptpcfg {store|show|load} \t\t\tExercise flexPTP's retained-config round trip", 1, 1, ptp_cfg);
}