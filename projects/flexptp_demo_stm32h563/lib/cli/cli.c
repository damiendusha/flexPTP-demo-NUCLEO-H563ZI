#include "cli.h"

#include <cmsis_os2.h>

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <blocking_io/blocking_fifo.h>
#include <standard_output/serial_io.h>
#include <standard_output/standard_output.h>

#define MAX(a, b) (((a) > (b)) ? (a) : (b))
#define MIN(a, b) (((a) < (b)) ? (a) : (b))

// ----- TASK PROPERTIES -----
/* 2.5 KB because the static bound of phase 7 of docs/static_analysis_plan.md puts the CLI at up
 * to 2 016 bytes, over 2 KB less its 10% margin. The deepest chain is a command that leaves a
 * multicast group, through the network driver; tools/stack/ checks it on every build. */
#define CLI_STACK_SIZE (2560)
#define CLI_TASK_NAME ("cli")
static osThreadId_t sTH;     // task handle
void task_cli(void *pParam); // task routine function
// ---------------------------

// structure for defining cli commands
struct CliCommand {
    CliToken_Type ppTok[MAX_TOKEN_N]; // tokens
    uint8_t tokCnt;                   // number of tokens in command without arguments
    uint8_t minArgCnt;                // minimal number of parameters
    char pHelp[MAX_HELP_LEN];         // help line
    char *pHint;                      // pointer to the hint part of the command (allocated on pHelp)
    uint8_t cmdLen;                   // length of the command string
    char *pPadding;                   // padding between command and hint parts (allocated on pHelp)
    fnCliCallback pCB;                // processing callback function
};

#define CLI_MAX_CMD_CNT (64) // limit on number of separate commands
// process_cli_line() keeps the matched command's index in an int8_t, -1 for none
_Static_assert(CLI_MAX_CMD_CNT <= INT8_MAX, "a command index must fit an int8_t");
static struct CliCommand spCliCmds[CLI_MAX_CMD_CNT];
static uint8_t sCliCmdCnt;
static bool sCmdsTidy = false;

#define CLI_INPUT_FIFO_BUFSIZE (512)
static BFifo sInputFifo;                         // input FIFO
static uint8_t sFifoMem[CLI_INPUT_FIFO_BUFSIZE]; // memory allocated for input FIFO

static bool sInitialized = false; // CLI is initialized

static osMutexId_t modifyMtx = NULL; // mutex protecting the command database

// removes a command; caller must already hold modifyMtx (see the definition for why)
static void cli_remove_command_locked(int cmdIdx);

// ---------------------------

// register and initialize task
void cli_init() {
    // in the beginning there are no registered commands
    sCliCmdCnt = 0;

    // initialize FIFO. The console is already up here, so a failure can simply be reported --
    // the CLI is unusable without its input FIFO, and silence would look like dead hardware.
    if (!bfifo_create(&sInputFifo, sFifoMem, CLI_INPUT_FIFO_BUFSIZE)) {
        MSG("Failed to create the CLI input FIFO!\n");
        return;
    }

    // initialize modification mutex
    modifyMtx = osMutexNew(NULL);

    osThreadAttr_t attr;
    memset(&attr, 0, sizeof(osThreadAttr_t));
    attr.stack_size = CLI_STACK_SIZE;
    attr.name = CLI_TASK_NAME;
    /* Priority stated explicitly. Under FreeRTOS this was left at zero and the shim
       substituted osPriorityNormal; ST's ThreadX wrapper instead REJECTS osPriorityNone (0)
       because it is below osPriorityIdle (1), and osThreadNew() returns NULL. See
       docs/threadx_porting_plan.md, S3. */
    attr.priority = osPriorityNormal;
    sTH = osThreadNew(task_cli, NULL, &attr);
    if (sTH == NULL) { // taszk létrehozása
        MSG("Failed to create CLI task!\n");
    }
}

// ---------------------------

#define CLI_LINEBUF_LENGTH (191)
#define TOK_ARR_LEN (16)

/* Copy a token and terminate it.
 *
 * strncpy() does NOT terminate when the source is at least as long as the limit, so a token of
 * exactly MAX_TOK_LEN characters or more left ppTok[i] unterminated and every later strcmp()
 * ran off the end into the next array element (finding N12). Copy one fewer and terminate. */
static void copy_token(char *dst, const char *src, uint32_t dstSize) {
    strncpy(dst, src, dstSize - 1U);
    dst[dstSize - 1U] = '\0';
}

static void tokenize_cli_line(char *pLine, CliToken_Type ppTok[], uint32_t tokMaxLen, uint32_t tokMaxCnt, uint32_t *pTokCnt) {
    uint32_t len = strlen(pLine);

    /* Local, one byte larger, and strtok_r.
     *
     * It was `static char pLineCpy[CLI_LINEBUF_LENGTH]` -- 191 bytes for a line that can be
     * 191 characters plus a terminator, so a full-length command overran a .bss object by one
     * byte. And being static, it was shared: this function is entered from the "cli" thread
     * parsing input AND from cli_register_command() on the "ptp" thread, which registers ~19
     * commands when flexPTP starts and re-registers them on `ptp reset`. modifyMtx protects
     * the command table, not this buffer -- and strtok()'s state was shared the same way
     * (finding N8). 192 bytes of stack costs nothing on a 2 KB task. */
    char pLineCpy[CLI_LINEBUF_LENGTH + 1];
    char *pSave = NULL;

    copy_token(pLineCpy, pLine, sizeof(pLineCpy));

    *pTokCnt = 0;

    // prevent processing if input is empty
    if (len == 0 || tokMaxCnt == 0) {
        return;
    }

    // first token
    char *pTok = strtok_r(pLineCpy, " ", &pSave);
    if (pTok == NULL) {
        return; // nothing but separators
    }
    copy_token(&ppTok[0][0], pTok, tokMaxLen);
    (*pTokCnt)++;

    // further tokens
    while ((*pTokCnt < tokMaxCnt) && (pTok != NULL)) {
        pTok = strtok_r(NULL, " ", &pSave);

        if (pTok != NULL) {
            copy_token(&ppTok[*pTokCnt][0], pTok, tokMaxLen); // store token
            (*pTokCnt)++;                                     // increment processed token count
        }
    }
}

#define HINT_DELIMITER ('\t')
#define MIN_GAP_IN_SPACES (3)
static uint32_t sHelpPadding = 0;

static void tidy_format_commands() {
    if (sCmdsTidy) {
        return;
    }

    // get maximal line length
    uint32_t i, max_line_length = 0;
    for (i = 0; i < sCliCmdCnt; i++) {
        // fetch command descriptor
        struct CliCommand *pCmd = &spCliCmds[i];

        // if this command is unprocessed
        if (pCmd->pHint == NULL) {
            // search for hint text
            char *pDelim = strchr(pCmd->pHelp, HINT_DELIMITER);

            if (pDelim == NULL) {
                pCmd->cmdLen = strlen(pCmd->pHelp);       // the whole line only contains the command, no hint
                pCmd->pHint = pCmd->pHelp + pCmd->cmdLen; // make the hint point to the terminating zero
            } else {
                // calculate the length of the command part
                pCmd->cmdLen = pDelim - pCmd->pHelp;

                // split help-line
                *pDelim = '\0';           // get command part
                pCmd->pHint = pDelim + 1; // get hint part

                // trim hint
                while (*(pCmd->pHint) <= ' ') {
                    pCmd->pHint++;
                }

                // allocate padding
                pCmd->pPadding = pCmd->pHint + strlen(pCmd->pHint) + 1;
            }
        }

        // update max line length
        max_line_length = MAX(max_line_length, pCmd->cmdLen);
    }

    // fill-in paddings
    for (i = 0; i < sCliCmdCnt; i++) {
        // fetch command descriptor
        struct CliCommand *pCmd = &spCliCmds[i];

        // calculate padding length
        uint8_t padLen = max_line_length - pCmd->cmdLen + MIN_GAP_IN_SPACES;

        // MSG("pHelp:    %x\npHint:    %d\npPadding: %d\n\n", pCmd->pHelp, pCmd->pHint - pCmd->pHelp, pCmd->pPadding - pCmd->pHint);

        // fill-in padding
        for (uint32_t k = 0; k < padLen; k++) {
            pCmd->pPadding[k] = ' ';
        }

        // terminating zero
        pCmd->pPadding[padLen] = '\0';
    }

    sCmdsTidy = true;

    // refresh help line padding
    sHelpPadding = max_line_length - 1 + MIN_GAP_IN_SPACES;
}

#define CLI_HISTORY_CMD "hist"

void process_cli_line(char *pLine) {
    CliToken_Type ppTok[TOK_ARR_LEN];
    uint32_t tokCnt = 0;

    // tokenize line received from user input
    tokenize_cli_line(pLine, ppTok, MAX_TOK_LEN, TOK_ARR_LEN, &tokCnt);

    if (tokCnt == 0) {
        return;
    }

    int ret = -1;

    // print help
    if (!strcmp(ppTok[0], "?") || !strcmp(ppTok[0], "help")) {
        // tidy-up help if not formatted yet
        tidy_format_commands();

        // ---- BUILT-IN commands ----

        // print "?"
        MSG("\n\n" ANSI_COLOR_BYELLOW "?" ANSI_COLOR_CYAN "%*cPrint this help (%d/%d)" ANSI_COLOR_RESET "\n", (int)sHelpPadding, ' ', sCliCmdCnt, CLI_MAX_CMD_CNT);

        // print "hist". In int throughout: strlen() is a size_t, which made the subtraction
        // unsigned whatever sHelpPadding was cast to, and with no commands registered
        // (sHelpPadding 2) it wrapped to 4294967295 and MAX() kept that as the width.
        int histPadding = MAX((int)sHelpPadding - ((int)strlen(CLI_HISTORY_CMD) - 1), 1);
        MSG(ANSI_COLOR_BYELLOW CLI_HISTORY_CMD ANSI_COLOR_CYAN "%*cPrint command history" ANSI_COLOR_RESET "\n", histPadding, ' ');

        // --------------

        uint8_t i;
        for (i = 0; i < sCliCmdCnt; i++) {
            MSG(ANSI_COLOR_BYELLOW "%s" ANSI_COLOR_RESET "%s" ANSI_COLOR_CYAN "%s" ANSI_COLOR_RESET "\n",
                spCliCmds[i].pHelp, spCliCmds[i].pPadding, spCliCmds[i].pHint);
        }

        MSG("\n\n");

        ret = 0;
    } else {
        // lookup command
        uint8_t i, k = 0, matchCnt = 0;
        int8_t n = -1;
        for (i = 0; i < sCliCmdCnt; i++) {
            matchCnt = 0;

            for (k = 0; k < spCliCmds[i].tokCnt && k < tokCnt; k++) {
                if (strcmp(ppTok[k], spCliCmds[i].ppTok[k]) != 0) {
                    break;
                } else {
                    matchCnt++;
                    if (matchCnt == spCliCmds[i].tokCnt) {
                        n = (int8_t)i;
                        break;
                    }
                }
            }

            if (n != -1) {
                break;
            }
        }

        // call command callback function
        if (n < 0) {
            ret = -1;
        } else {
            struct CliCommand *pCmd = &spCliCmds[n];
            uint8_t argc = tokCnt - pCmd->tokCnt;

            if (argc < pCmd->minArgCnt) {
                MSG(ANSI_COLOR_BRED "Insufficient parameters, see help! (" ANSI_COLOR_BYELLOW "?" ANSI_COLOR_BRED ")\n" ANSI_COLOR_RESET);
            } else {
                ret = pCmd->pCB(&ppTok[pCmd->tokCnt], argc);
            }
        }
    }

    if (ret < 0) {
        MSG(ANSI_COLOR_BRED "Unknown command or bad parameter: '" ANSI_COLOR_RESET "%s" ANSI_COLOR_BRED
                            "', see help! (" ANSI_COLOR_BYELLOW "?" ANSI_COLOR_BRED ")\n" ANSI_COLOR_RESET,
            pLine);
    }
}

#define HISTORY_STACK_DEPTH (8)
static char sppCmdHistStk[HISTORY_STACK_DEPTH][CLI_LINEBUF_LENGTH + 1]; // 0: newest element
static int16_t sHistStkLevel = 0;

static void put_onto_cmd_hist_stk(const char *pLine) {
    // if input line is empty, then stop
    if (*pLine == '\0') {
        return;
    }

    // if newly issued command is the last one, then don't push the stack
    uint16_t newLen = strlen(pLine);
    uint16_t firstLen = strlen(sppCmdHistStk[0]);
    if (!strncmp(pLine, sppCmdHistStk[0], MAX(firstLen, newLen))) {
        return;
    }

    // push elements one slot deeper: every row down by one, the oldest falling off the end.
    // Whole rows, in one memmove, rather than a strcpy per row: strcpy reads its source to the
    // terminator, so copying row i into row i+1 -- the next 192 bytes -- was only free of
    // overlap because get_line() never lets a line reach the end of its row. memmove asks
    // nothing of the contents (-Wanalyzer-overlapping-buffers, on the ARM build).
    memmove(sppCmdHistStk[1], sppCmdHistStk[0], sizeof(sppCmdHistStk) - sizeof(sppCmdHistStk[0]));

    // copy the new data
    // Bounded: get_line() stops a line at CLI_LINEBUF_LENGTH characters, and each row holds
    // CLI_LINEBUF_LENGTH + 1.
    // NOLINTNEXTLINE(clang-analyzer-security.insecureAPI.strcpy)
    strcpy(sppCmdHistStk[0], pLine);

    // increase stack level
    sHistStkLevel = MIN(sHistStkLevel + 1, HISTORY_STACK_DEPTH);

    //MSG("Pushed: %s\nLevel: %d\n", pLine, sHistStkLevel);
}

void cli_print_hist_stk() {
    MSG(ANSI_COLOR_BYELLOW "History stack level: " ANSI_COLOR_BGREEN "%d\n\n" ANSI_COLOR_RESET, sHistStkLevel);

    for (int16_t i = 0; i < sHistStkLevel; i++) {
        MSG(ANSI_COLOR_BYELLOW "%2d" ANSI_COLOR_RESET ":" ANSI_COLOR_CYAN " %s\n" ANSI_COLOR_RESET, i, sppCmdHistStk[i]);
    }
}

// special keycodes
#define KC_BS (8)
#define KC_ESC (27)
#define KC_HOME (91)
#define KC_DEL (127)

static void get_line(char *pStr, size_t *pLen) {
    getline_start:

    (*pLen) = 0;

    char c = '\0';          // currect character
    bool escString = false; // mark that we are processing an escape sequence
    uint8_t escPos = 0;     // escape sequence position
    char escParam[4] = {0}; // escape sequence parameters; zeroed so a sequence that stores
                            // nothing (ESC [ ~) cannot dispatch on uninitialised stack
    bool noMod = true;      // no modification happened to the input line so far
    int8_t histIdx = -1;    // history index

    while (c != '\r' && c != '\n' && (*pLen) < CLI_LINEBUF_LENGTH) {
        bfifo_wait_avail(&sInputFifo);                                // wait for availbale data
        uint32_t readLen = bfifo_read(&sInputFifo, (uint8_t *)&c, 1); // read characters
        if (readLen > 0) {
            bfifo_pop(&sInputFifo, readLen, osWaitForever); // pop the character read
        } else {
            continue;
        }

        // ESC received
        if (c == KC_ESC) {
            escString = true;
            escPos = 0;
            continue; // read next char
        }

        // if not in the middle of an escape sequence
        if (!escString) {
            MSGchar(c); // echo the character just read
        }

        if (!escString) { // normal character received
            if ((c >= ' ') && (c != KC_DEL)) {
                pStr[(*pLen)++] = c;
            } else if ((c == KC_BS) || (c == KC_DEL)) {
                noMod = false;
                if ((*pLen > 0)) {
                    (*pLen)--;
                    MSGchar(' ');
                    MSGchar(KC_BS);
                }
            } else if (c == '\t') {
            }
        } else {                                   // if escape string has been received
            escPos++;                              // increment ESC sequence position
            if (escPos == 1) {                     // examine first character
                if (!((c == '[') || (c == 'O'))) { // first character must be either '[' or 'O'
                    escString = false;
                }
            } else if (escPos > 1) {           // we are scanning the parameter
                uint8_t paramIdx = escPos - 2; // calculate parameter character index

                /* Store BEFORE dispatching. The switch below used to read escParam[0] one
                 * iteration before this assignment ran, so for a three-character sequence --
                 * ESC [ A, i.e. every arrow key -- it dispatched on the *previous* sequence's
                 * final letter, and on uninitialised stack for the first press of each line.
                 * Up/Down history therefore acted one keypress behind.
                 *
                 * Bounded, too: paramIdx is escPos - 2 and the loop only leaves escape state
                 * on '~' or an uppercase letter, so a longer sequence -- a bracketed paste
                 * (ESC [ 200 ~), a cursor report (ESC [ 24;80 R), a multi-digit function key --
                 * walked straight off the end of this four-byte stack array. */
                if ((c != '~') && (paramIdx < (uint8_t)sizeof(escParam))) {
                    escParam[paramIdx] = c;
                }

                // a number might be followed by another alphanumeric character, but no letter precedes further sections of the parameter
                // tilde marks the end of the escape sequence
                if ((c == '~') || ((c >= 'A') && (c <= 'Z'))) {
                    escString = false;

                    // process escape sequence
                    switch (escParam[0]) {
                    case 'A':        // UP
                    case 'B': {      // DOWN
                        if (noMod) { // replace only if no modification has made to the input buffer
                            // increment/decrement history index
                            bool up = escParam[0] == 'A';
                            if (up) {
                                histIdx = MIN(sHistStkLevel - 1, histIdx + 1);
                            } else {
                                histIdx = MAX(-1, histIdx - 1);
                            }

                            // replace input line
                            MSGchar('\r');                // return carriage
                            MSG("%*c", (int)*pLen, ' '); // fill line with spaces
                            MSGchar('\r');                // return carriage again

                            if (histIdx > -1) {
                                char *histLine = sppCmdHistStk[histIdx];
                                // Bounded: a history row holds at most CLI_LINEBUF_LENGTH characters, and
                                // sLineBuf as many.
                                // NOLINTNEXTLINE(clang-analyzer-security.insecureAPI.strcpy)
                                strcpy(pStr, histLine); // replace the buffer with the line from the history
                                MSGraw(histLine); // fetch the line from the history stack
                                *pLen = strlen(histLine);
                            }
                        }
                    } break;
                    default: // any other escape sequence is consumed and ignored
                        break;
                    }
                }
            }
        }
    }

    // insert NULL-termination
    pStr[*pLen] = '\0';

    // print a CRLF sequence
    MSGraw("\r\n");

    // trim the line

    /* Left trim, in place. Advancing the local pointer only trimmed the copy inside this
     * function -- task_cli() then passed the original sLineBuf to process_cli_line(), so a
     * command typed with leading whitespace still failed to match. memmove because the
     * regions overlap. */
    {
        char *pFirst = pStr;
        while ((*pFirst != '\0') && (*pFirst <= ' ')) {
            pFirst++;
        }
        if (pFirst != pStr) {
            size_t remaining = strlen(pFirst) + 1U; // include the terminator
            memmove(pStr, pFirst, remaining);
        }
    }

    // right trim
    for (int16_t i = ((int16_t)strlen(pStr)) - 1; (i > -1) && (pStr[i] <= ' '); i--) {
        pStr[i] = '\0';
    }
    
    // put line onto history stack if command was not "history"
    if (strcmp(pStr, CLI_HISTORY_CMD) != 0) {
        put_onto_cmd_hist_stk(pStr);
    } else {
        cli_print_hist_stk(); // print stack and restart processing (don't return from the function)
        goto getline_start;
    }
}

static char sLineBuf[CLI_LINEBUF_LENGTH + 1];

// task routine function
void task_cli(void *pParam) {
    size_t len;

    // CLI became initialized now!
    sInitialized = true;

    // notify the world, that CLI is ON!
    MSG("Type '" ANSI_COLOR_BYELLOW "?" ANSI_COLOR_RESET "' to display help!\n");

    while (1) {
        get_line(sLineBuf, &len);
        process_cli_line(sLineBuf);
    }
}

void serial_io_rx_callback(const uint8_t *data, uint32_t size) {
    if (sInitialized) { // push only, if the CLI had been initialized before
        bfifo_push(&sInputFifo, data, size);
    }
}

int cli_register_command(char *pCmdParsHelp, uint8_t cmdTokCnt,
                         uint8_t minArgCnt, fnCliCallback pCB) {
    // if command storage is full, then return -1;
    if (sCliCmdCnt == CLI_MAX_CMD_CNT) {
        return -1;
    }

    // acquire mutex
    osMutexAcquire(modifyMtx, osWaitForever);

    // obtain pointer to first unused command space
    struct CliCommand *pCmd = &spCliCmds[sCliCmdCnt];

    // tokenize the first part of the line (run until cmkTokCnt tokens have been fetched)
    /* Clamp against the destination's own capacity. pCmd->ppTok is CliToken_Type[MAX_TOKEN_N]
     * (8), but this clamped against TOK_ARR_LEN (16) -- the size of the *caller's* token array
     * in process_cli_line(), a different buffer entirely. A command registered with 9 to 16
     * tokens would have written past ppTok and straight into tokCnt, minArgCnt and pHelp, which
     * follow it in the struct. No current command exceeds three tokens, so this is latent
     * rather than live, but the clamp named the wrong limit. */
    uint32_t tokCnt = 0;
    tokenize_cli_line(pCmdParsHelp, pCmd->ppTok, MAX_TOK_LEN,
                      (cmdTokCnt > MAX_TOKEN_N ? MAX_TOKEN_N : cmdTokCnt), &tokCnt);
    pCmd->tokCnt = (uint8_t)tokCnt;

    // store minimal argument count parameter
    pCmd->minArgCnt = minArgCnt;

    // copy help line, terminated: strncpy leaves it open when the source reaches the limit,
    // and everything downstream -- strchr for the '\t', strlen for the padding -- assumes a
    // terminator (finding N12). The longest line today is ~75 chars against MAX_HELP_LEN 192,
    // so this is latent rather than live, but nothing enforces that.
    copy_token(pCmd->pHelp, pCmdParsHelp, MAX_HELP_LEN);

    // zero out hint part (tidy() will fill it)
    pCmd->pHint = NULL;

    // store callback function pointer
    pCmd->pCB = pCB;

    // increase the amount of commands stored
    sCliCmdCnt++;

    // clean up if the same command registered before
    uint8_t i, t;
    int duplicate_idx = -1;
    for (i = 0; i < (sCliCmdCnt - 1); i++) {
        if (spCliCmds[i].tokCnt == cmdTokCnt) {
            for (t = 0; t < cmdTokCnt; t++) {
                if (strcmp(spCliCmds[i].ppTok[t], pCmd->ppTok[t]) != 0) {
                    break;
                }
            }

            if (t == cmdTokCnt) {
                duplicate_idx = i;
                break;
            }
        }
    }

    if (duplicate_idx > -1) {
        // NOT cli_remove_command(): modifyMtx is held here and is not recursive.
        cli_remove_command_locked(duplicate_idx);
    }

    sCmdsTidy = false; // commands are untidy

    // release mutex
    osMutexRelease(modifyMtx);

    return sCliCmdCnt - 1;
}

/* Remove a command from the table. The caller MUST already hold modifyMtx.
 *
 * This exists so that cli_register_command(), which removes a duplicate while holding the
 * mutex, does not have to re-acquire it: modifyMtx is created with osMutexNew(NULL), which
 * the CMSIS-RTOS2 shim maps onto xSemaphoreCreateMutex() -- a NON-recursive FreeRTOS mutex.
 * Taking it a second time from the owning task blocks that task on itself for ever.
 * (configUSE_RECURSIVE_MUTEXES enables the recursive API; it does not change what a plain
 * mutex does.) */
static void cli_remove_command_locked(int cmdIdx) {
    if ((cmdIdx < 0) || (cmdIdx >= (int)sCliCmdCnt)) {
        return;
    }

    uint8_t i;
    for (i = cmdIdx; i < sCliCmdCnt - 1; i++) {
        /* pHelp is an array *inside* the struct, and pHint/pPadding point into it, so a
         * straight struct copy leaves them addressing the SOURCE slot's buffer. The
         * padding fill in tidy_format_commands() would then write into a different
         * command's help text.
         *
         * Rebase them onto the destination rather than clearing them: tidy_format_commands()
         * replaces the '\t' delimiter with '\0' the first time it splits an entry, so it
         * cannot re-derive a hint it has already formatted -- it would find no delimiter,
         * take the "no hint" branch, and leave pPadding NULL for the padding loop to
         * dereference. Offsets survive the copy; absolute pointers do not. */
        const struct CliCommand *src = &spCliCmds[i + 1];
        ptrdiff_t hintOff = (src->pHint != NULL) ? (src->pHint - src->pHelp) : -1;
        ptrdiff_t padOff = (src->pPadding != NULL) ? (src->pPadding - src->pHelp) : -1;

        spCliCmds[i] = *src;

        spCliCmds[i].pHint = (hintOff >= 0) ? (spCliCmds[i].pHelp + hintOff) : NULL;
        spCliCmds[i].pPadding = (padOff >= 0) ? (spCliCmds[i].pHelp + padOff) : NULL;
    }

    sCliCmdCnt--;

    // Column width is derived from the whole table, so dropping an entry can change it.
    sCmdsTidy = false;
}

void cli_remove_command(int cmdIdx) {
    // acquire mutex
    osMutexAcquire(modifyMtx, osWaitForever);

    // Single exit that always releases. The original range-checked *after* acquiring and
    // returned from inside the critical section, so one out-of-range index wedged the
    // command database permanently.
    cli_remove_command_locked(cmdIdx);

    // release mutex
    osMutexRelease(modifyMtx);
}

// removes bunch of commands, terminated by -1
//
// From the last handle back to the first, under one hold of the mutex. A handle is the command's
// index, and removing one moves every later command down a slot. Removed first to last, the second
// handle of an array in registration order already points one entry too far: each removal after
// the first took the wrong command, and the last ones took none. Last to first, every handle still
// names its own command when its turn comes -- given the array is in the order the handles were
// handed out, which is how a caller builds one. Holding the mutex throughout means no registration
// can shift the table between two removals.
void cli_remove_command_array(int *pCmdHandle) {
    size_t n = 0;
    while (pCmdHandle[n] != -1) {
        n++;
    }

    osMutexAcquire(modifyMtx, osWaitForever);
    while (n > 0) {
        n--;
        cli_remove_command_locked(pCmdHandle[n]);
    }
    osMutexRelease(modifyMtx);
}
