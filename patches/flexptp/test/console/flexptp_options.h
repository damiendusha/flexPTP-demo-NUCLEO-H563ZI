/* The OS-less options, with flexPTP's two CLI hooks bound to this project's own CLI, lib/cli/cli.c,
 * as both firmwares bind them (flexptp_options.h in each). For the console fuzz target
 * (fuzz/console_uut.c), where flexPTP's command handlers run on whatever the line editor makes of
 * the input. */
#ifndef FLEXPTP_TEST_OPTIONS_CONSOLE
#define FLEXPTP_TEST_OPTIONS_CONSOLE

#include "osless/flexptp_options.h"

#include "cli.h"

#define CLI_REG_CMD(cmd_hintline, n_cmd, n_min_arg, cb) cli_register_command(cmd_hintline, n_cmd, n_min_arg, cb)
#define CLI_REMOVE_CMD(cmd_handle) cli_remove_command(cmd_handle)

#endif
