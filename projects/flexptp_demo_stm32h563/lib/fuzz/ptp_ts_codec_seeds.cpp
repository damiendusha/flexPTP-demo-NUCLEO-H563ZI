// Seeds for ptp_ts_codec_fuzz: the driver's own layout -- the frame copied at +2, so 16 bytes of
// headroom -- and the boundary either side of the 12 the convention needs.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "seeds.h"

namespace {

std::vector<std::uint8_t> seed(std::uint8_t headroom, std::uint8_t skew) {
    std::vector<std::uint8_t> b{headroom, skew};
    // 123456789 ns, second 0x6553F100, little-endian as NetX Duo stores them, then second_high.
    const std::vector<std::uint8_t> words{0x15, 0xCD, 0x5B, 0x07, 0x00, 0xF1, 0x53, 0x65, 0x00, 0x00, 0x00, 0x00};
    for (std::uint8_t i = 0; i < headroom; i++) {
        b.push_back(static_cast<std::uint8_t>(0xE0U + i));
    }
    const std::size_t n = (headroom < words.size()) ? headroom : words.size();
    std::copy(words.begin(), words.begin() + static_cast<std::ptrdiff_t>(n), b.begin() + 2);
    return b;
}

}  // namespace

int main(int argc, char **argv) {
    return fuzz::seeds_main(argc, argv,
                            {
                                {"driver_layout", seed(16, 2)},
                                {"exactly_enough", seed(12, 0)},
                                {"one_short", seed(11, 1)},
                                {"none", seed(0, 3)},
                            });
}
