#ifndef STANDARD_OUTPUT_STANDRAD_OUTPUT
#define STANDARD_OUTPUT_STANDRAD_OUTPUT

#include "term_colors.h"

void MSG_init(void); // create MSG()'s lock; call once, before the scheduler starts
/* printf()'s checking, which embfmt has earned: since patches/embfmt/0002 every length it
 * accepts reads the type C gives it. Without the attribute nothing compared a format with its
 * arguments: nine calls passed a uint32_t -- an unsigned long here -- to an int conversion, and
 * one a size_t, which only the host, where it is 64-bit, could show.
 * What the check cannot see is what embfmt lacks: it has d i u x X p c s f e, the flags 0, space
 * and +, and the lengths l and ll -- not the - flag (a "%-10s" desynchronises the argument walk;
 * see os_info() in cmds.c), h, hh, z, j, t, L, o, g or a. Its own %k, the check would reject. */
void MSG(const char *format, ...) __attribute__((format(printf, 1, 2))); // custom printf() replacement
void MSGchar(char c); // print a single character
void MSGraw(const char * str); // print a raw string

#endif /* STANDARD_OUTPUT_STANDRAD_OUTPUT */
