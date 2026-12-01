// A fuzz input, read front to back.
//
// libFuzzer ships FuzzedDataProvider, but only with clang: every fuzz target here is also a test
// that replays its corpus under GCC, so the harnesses read their input through this instead. Past
// the end, every read returns zeros and exhausted() turns true, so a harness need not check the
// length before each field -- it checks once per step, and a truncated input is simply a shorter
// run.
#ifndef TOOLS_FUZZ_FUZZ_INPUT_H
#define TOOLS_FUZZ_FUZZ_INPUT_H

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace fuzz {

class Input {
  public:
    Input(const std::uint8_t *data, std::size_t size) : data_(data), size_(size) {}

    bool exhausted() const { return pos_ >= size_; }
    std::size_t remaining() const { return exhausted() ? 0U : size_ - pos_; }

    std::uint8_t u8() {
        if (exhausted()) {
            pos_ = size_ + 1U;  // so that exhausted() stays true after a read past the end
            return 0U;
        }
        return data_[pos_++];
    }

    // Big-endian, as on the wire, so that a corpus file reads the way a packet capture does. One
    // read per statement: the two operands of `|` are unsequenced, so `(u8() << 8) | u8()` may
    // take its bytes in either order, and GCC's replay and clang's fuzzer would disagree on
    // what an input means.
    std::uint16_t u16() {
        const unsigned hi = u8();
        const unsigned lo = u8();
        return static_cast<std::uint16_t>((hi << 8U) | lo);
    }
    std::uint32_t u32() {
        const std::uint32_t hi = u16();
        const std::uint32_t lo = u16();
        return (hi << 16U) | lo;
    }

    // Up to n bytes, fewer if the input ends first; returns how many were copied.
    std::size_t bytes(std::uint8_t *out, std::size_t n) {
        const std::size_t take = (n < remaining()) ? n : remaining();
        if (take > 0U) {
            std::memcpy(out, data_ + pos_, take);
        }
        pos_ += take;
        if (take < n) {
            pos_ = size_ + 1U;
        }
        return take;
    }

    // The rest of the input, consumed.
    const std::uint8_t *rest(std::size_t *n) {
        *n = remaining();
        const std::uint8_t *p = data_ + (exhausted() ? size_ : pos_);
        pos_ = size_ + 1U;
        return p;
    }

  private:
    const std::uint8_t *data_;
    std::size_t size_;
    std::size_t pos_ = 0U;
};

}  // namespace fuzz

#endif  // TOOLS_FUZZ_FUZZ_INPUT_H
