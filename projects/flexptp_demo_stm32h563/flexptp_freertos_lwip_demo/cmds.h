#ifndef SRC_CMDS
#define SRC_CMDS

#include <cli/cli.h>

/**
 * Initialize CLI commands.
*/
void cmd_init(void);

/**
 * How many times flexPTP has raised a user event, by PtpUserEventCode. Defined in main.c beside
 * flexptp_user_event_cb(), which counts them; read by `osinfo`.
 */
uint32_t flexptp_uev_count(unsigned uev);


#endif /* SRC_CMDS */