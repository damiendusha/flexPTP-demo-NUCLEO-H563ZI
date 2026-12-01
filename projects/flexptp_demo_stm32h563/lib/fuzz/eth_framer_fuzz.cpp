// eth_framer against a reference: the header writer and the saturating append.
//
// Not much input space, and the unit tests walk most of it; what a fuzzer adds is every
// (capacity, offset, length) combination the append can be handed, each checked byte for byte
// against a model written the other way round -- and each copy into a heap buffer of exactly the
// capacity, so that ASan sees a write one past it.
//
// Input: payload kind, the two addresses as NetX Duo's msw/lsw words, a capacity, then appends
// until the input runs out. Each is a flag byte -- bit 7, a new offset follows; bit 6, pass a
// null source -- and a length, then that many bytes.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "fuzz_input.h"

extern "C" {
#include "eth/eth_framer.h"
}

namespace {

void require(bool ok) {
    if (!ok) {
        std::abort();
    }
}

// The header the way a reader of the standard would build it: each address as one 48-bit value,
// six bytes most significant first; the top 16 bits of msw are not part of it.
void reference_header(std::uint8_t *out, std::uint32_t dmsw, std::uint32_t dlsw, std::uint32_t smsw,
                      std::uint32_t slsw, std::uint16_t type) {
    const std::uint64_t dst = (static_cast<std::uint64_t>(dmsw & 0xFFFFU) << 32) | dlsw;
    const std::uint64_t src = (static_cast<std::uint64_t>(smsw & 0xFFFFU) << 32) | slsw;
    for (unsigned i = 0U; i < 6U; i++) {
        out[i] = static_cast<std::uint8_t>(dst >> (8U * (5U - i)));
        out[6U + i] = static_cast<std::uint8_t>(src >> (8U * (5U - i)));
    }
    out[12] = static_cast<std::uint8_t>(type >> 8);
    out[13] = static_cast<std::uint8_t>(type & 0xFFU);
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    fuzz::Input in(data, size);

    // The four kinds only. The function's default case covers a C caller's out-of-range value,
    // but in C++ such a value of this enum is itself undefined behaviour, so it cannot be built.
    const auto kind = static_cast<EthFramerPayload>(in.u8() % 4U);
    const std::uint32_t dmsw = in.u32();
    const std::uint32_t dlsw = in.u32();
    const std::uint32_t smsw = in.u32();
    const std::uint32_t slsw = in.u32();

    const std::uint16_t type = eth_framer_ethertype(kind);
    require((type == 0x0800U) || (type == 0x86DDU) || (type == 0x0806U) || (type == 0x8035U));

    // Exactly 14 bytes on the heap: a fifteenth write is ASan's.
    std::unique_ptr<std::uint8_t[]> header(new std::uint8_t[ETH_FRAMER_HEADER_SIZE]);
    eth_framer_write_header(header.get(), dmsw, dlsw, smsw, slsw, type);
    std::uint8_t expect[ETH_FRAMER_HEADER_SIZE];
    reference_header(expect, dmsw, dlsw, smsw, slsw, type);
    require(std::memcmp(header.get(), expect, sizeof(expect)) == 0);

    // A capacity up to a jumbo frame, and a buffer of exactly that size, zeroed, beside a model
    // of what it should hold. new[0] is a valid zero-length allocation, so a capacity of zero is
    // tested as well.
    const std::uint32_t cap = in.u16() % 9019U;
    std::unique_ptr<std::uint8_t[]> buf(new std::uint8_t[cap]());
    std::vector<std::uint8_t> model(cap, 0U);
    std::uint32_t offset = 0U;

    while (!in.exhausted()) {
        const std::uint8_t op = in.u8();
        // Mostly the running offset, as the driver walks a packet chain; sometimes any offset at
        // all, past the capacity included, which the function must survive as well.
        if ((op & 0x80U) != 0U) {
            offset = in.u16();
        }
        const std::uint16_t len = in.u16() % 2048U;
        std::vector<std::uint8_t> src(len);
        const std::size_t got = in.bytes(src.data(), len);
        const bool null_src = ((op & 0x40U) != 0U);

        const std::uint32_t before = offset;
        offset = eth_framer_append(buf.get(), cap, offset, null_src ? nullptr : src.data(),
                                   static_cast<std::uint32_t>(got));

        if ((before >= cap) || (got == 0U) || null_src) {
            require(offset == ((before > cap) ? cap : before));  // and nothing copied
        } else {
            const std::uint32_t room = cap - before;
            const std::uint32_t take = (got < room) ? static_cast<std::uint32_t>(got) : room;
            require(offset == before + take);
            std::memcpy(model.data() + before, src.data(), take);
        }
        require((cap == 0U) || (std::memcmp(buf.get(), model.data(), cap) == 0));
    }
    return 0;
}
