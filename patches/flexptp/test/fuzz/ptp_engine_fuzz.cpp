// flexPTP's receive path, fuzzed: the real engine, as patched, fed any sequence of datagrams,
// heartbeats and setting changes (ptp_engine_driver.h has the input format).
//
// What a fuzzer adds to rx_validation_test and the board's HIL `fuzz` scenario: those throw chosen
// malformed messages at an engine in a chosen state; this throws everything at every state the
// seeds and the mutations reach, with ASan and UBSan watching and a bound on what the engine
// transmits in reply.
#include <cstddef>
#include <cstdint>

#include "ptp_engine_driver.h"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    (void)ptpfuzz::run(data, size);
    return 0;
}
