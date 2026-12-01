// ptp_ts_codec_extract() against its contract.
//
// One decision -- is the headroom large enough -- and one read. The buffer is a heap allocation
// of exactly the headroom the caller declares, at an odd address when the input asks for one,
// so a read past what the caller promised is ASan's and a misaligned word load is UBSan's.
//
// Input: the headroom, an alignment offset, then the buffer's bytes.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "fuzz_input.h"

extern "C" {
#include "ptp/ptp_ts_codec.h"
}

namespace {

void require(bool ok) {
    if (!ok) {
        std::abort();
    }
}

std::uint32_t le32(const std::uint8_t *p) {
    // What nx_link.c's ULONG stores leave in memory on this little-endian part.
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    fuzz::Input in(data, size);
    const std::uint32_t headroom = in.u8() % 64U;
    const std::uint32_t skew = in.u8() % 4U;

    // A vector's own allocation is exactly its size, so ASan's redzone starts at the end.
    std::vector<std::uint8_t> block(skew + headroom, 0U);
    std::uint8_t *start = block.data() + skew;
    in.bytes(start, headroom);

    PtpTsCodecResult out;
    std::memset(&out, 0xA5, sizeof(out));
    const bool ok = ptp_ts_codec_extract(start, headroom, &out);

    require(ok == (headroom >= PTP_TS_HEADROOM_BYTES));
    if (ok) {
        require(out.nanosec == le32(start));
        require(out.sec == le32(start + 4));
    } else {
        require((out.sec == 0U) && (out.nanosec == 0U));
    }

    // And a null buffer, which it must refuse whatever the headroom says.
    std::memset(&out, 0xA5, sizeof(out));
    require(!ptp_ts_codec_extract(nullptr, headroom, &out));
    require((out.sec == 0U) && (out.nanosec == 0U));
    return 0;
}
