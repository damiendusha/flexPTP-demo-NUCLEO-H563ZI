// The console: lib/cli/cli.c's line editor, history and tokenizer, and flexPTP's command handlers
// behind it, fed any bytes a terminal can send (console_uut.c has the setting).
//
// The CLI's defects were in exactly these paths -- a static line copy shared between threads (N8),
// a token of the maximum length left unterminated (N12), an escape sequence that walked off a
// four-byte buffer -- and flexPTP's handlers parse numbers from the same input with atoi() and
// atof(). ASan and UBSan watch all of it; stopping flexPTP at the end must leave the CLI's table
// empty, which is U16's promise.
#include <cstddef>
#include <cstdint>

#include "console_uut.h"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    console_uut_run(data, size);
    return 0;
}
