// Seeds for eth_framer_fuzz: a header and a packet chain the way the NetX Duo driver builds one,
// and the edges of the append -- a full buffer, a zero capacity, an offset past the end.
#include <cstdint>
#include <vector>

#include "seeds.h"

namespace {

using Bytes = std::vector<std::uint8_t>;

void put16(Bytes &b, std::uint16_t v) {
    b.push_back(static_cast<std::uint8_t>(v >> 8));
    b.push_back(static_cast<std::uint8_t>(v & 0xFFU));
}

void put32(Bytes &b, std::uint32_t v) {
    put16(b, static_cast<std::uint16_t>(v >> 16));
    put16(b, static_cast<std::uint16_t>(v & 0xFFFFU));
}

// Kind, then 01:1B:19:00:00:00 (PTP's E2E group) from 56:00:1E:00:04:51 (the board), as msw/lsw.
Bytes header(std::uint8_t kind, std::uint16_t cap) {
    Bytes b;
    b.push_back(kind);
    put32(b, 0x0000011BU);
    put32(b, 0x19000000U);
    put32(b, 0x00005600U);
    put32(b, 0x1E000451U);
    put16(b, cap);
    return b;
}

void append(Bytes &b, std::uint16_t len, std::uint8_t fill, bool null_src = false) {
    b.push_back(null_src ? 0x40U : 0x00U);
    put16(b, len);
    for (std::uint16_t i = 0; i < len; i++) {
        b.push_back(static_cast<std::uint8_t>(fill + i));
    }
}

void append_at(Bytes &b, std::uint16_t offset, std::uint16_t len, std::uint8_t fill) {
    b.push_back(0x80U);
    put16(b, offset);
    put16(b, len);
    for (std::uint16_t i = 0; i < len; i++) {
        b.push_back(static_cast<std::uint8_t>(fill + i));
    }
}

}  // namespace

int main(int argc, char **argv) {
    std::vector<fuzz::Seed> seeds;

    {   // A UDP datagram in three chain links, as drv_send() flattens one: the 14-byte header's
        // room, then the IP and UDP headers, then a 44-byte Sync.
        Bytes b = header(0, 1536);
        append_at(b, 14, 20, 0x45);
        append(b, 8, 0x01);
        append(b, 44, 0x10);
        seeds.push_back({"udp_chain", b});
    }
    {   // Appends that reach the capacity exactly, then one more.
        Bytes b = header(2, 64);
        append(b, 60, 0x00);
        append(b, 4, 0x80);
        append(b, 1, 0xFF);
        seeds.push_back({"fills_exactly", b});
    }
    {   // One append longer than the room left.
        Bytes b = header(1, 100);
        append_at(b, 90, 40, 0x20);
        seeds.push_back({"overlong_append", b});
    }
    {   // Zero capacity, a null source, and an offset beyond the capacity.
        Bytes b = header(3, 0);
        append(b, 10, 0x30);
        seeds.push_back({"zero_capacity", b});
        Bytes c = header(0, 32);
        append(c, 8, 0x40, true);
        append_at(c, 200, 8, 0x50);
        append(c, 8, 0x60);
        seeds.push_back({"null_source_offset_past_end", c});
    }
    return fuzz::seeds_main(argc, argv, seeds);
}
