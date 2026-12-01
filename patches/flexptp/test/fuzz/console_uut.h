/* The console, driven from a fuzz input: console_uut.c says how. */
#ifndef FLEXPTP_TEST_FUZZ_CONSOLE_UUT_H
#define FLEXPTP_TEST_FUZZ_CONSOLE_UUT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One session: a fresh CLI and a fresh flexPTP, the input typed at the console a few bytes per
   receive interrupt (the first byte says how many), each line run, then flexPTP stopped. Aborts if
   stopping it leaves any command it registered. */
void console_uut_run(const uint8_t *data, size_t size);

/* Commands in the CLI's table now. */
int console_uut_commands(void);

#ifdef __cplusplus
}
#endif

#endif
