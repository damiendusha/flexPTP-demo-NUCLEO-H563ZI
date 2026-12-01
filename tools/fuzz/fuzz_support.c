/* Linked into every fuzz target: what the sanitizers do on a report.
 *
 * hermetic-llvm compiles UBSan recoverable -- it prints a report and carries on -- and libFuzzer
 * only notices a crash. So a fuzzer would scroll past undefined behaviour and keep the input that
 * caused it as just another corpus entry. The runtime asks for these defaults before it reads
 * UBSAN_OPTIONS, so they hold however the binary is started: by tools/fuzz/fuzz.sh, by a
 * target's _run launcher, or by hand on a crash file. UBSAN_OPTIONS still overrides them.
 *
 * Harmless where UBSan is absent: nothing calls the function. Under --config=asan GCC compiles
 * the checks non-recoverable already (-fno-sanitize-recover=all), so there it changes nothing.
 */

/* The runtime looks the symbol up by name; nothing in the program calls it. */
const char *__ubsan_default_options(void);

const char *__ubsan_default_options(void) { return "halt_on_error=1:print_stacktrace=1"; }
