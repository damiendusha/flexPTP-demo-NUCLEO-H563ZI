// flexPTP's real engine, driven one step at a time from a fuzz input -- and recorded, for the seeds.
//
// The engine runs as rx_validation_test runs it: OS-less, on the fake port, synchronous. A fuzz
// input is a sequence of steps, each one byte of opcode and its operands:
//
//   00tttttt  a frame: t bit 0 is the transport (0 IPv4, 1 802.3); a u16 length (mod 1501) and
//             that many bytes, received now -- ptp_receive_enqueue() then task_ptp()
//   01nnnnnn  n+1 heartbeat ticks of virtual time, each ptp_heartbeat_tmr_cb() then task_ptp()
//   10tttttt  a frame received at a given time: u32 seconds, u32 nanoseconds (mod 10^9, as a MAC
//             reports them), then as above
//   11ssssss  a setting, s mod kSettingCount, with a u8 value: what the CLI or a profile changes
//             under the engine while it runs
//
// Each input starts from a fresh engine (begin()) and ends by unregistering it (end()), so no
// input inherits another's state. The seeds are written by running a simulated master against the
// same engine through a Recorder, which emits the steps it took; replaying them repeats the session
// exactly, since the engine, the fake clock and the fake port are all deterministic.
#ifndef FLEXPTP_TEST_FUZZ_PTP_ENGINE_DRIVER_H
#define FLEXPTP_TEST_FUZZ_PTP_ENGINE_DRIVER_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ptpfuzz {

enum Op : std::uint8_t {
    kFrame = 0x00,
    kTicks = 0x40,
    kFrameAt = 0x80,
    kSetting = 0xC0,
};

enum Setting : std::uint8_t {
    kTransport = 0,        // value bit 0: 802.3 rather than IPv4
    kDelayMechanism,       // value bit 0: P2P rather than E2E
    kTransportSpecific,    // value bit 0: 802.1AS
    kDomain,               // the value
    kProfile,              // preset number value, modulo the presets
    kPriority1,            // the value
    kPreferMaster,         // value 0: unprefer; otherwise a clock identity of value's bytes
    kSettingCount,
};

constexpr std::size_t kMaxFrame = 1500;
// Across one input. Enough for minutes of virtual time; a bound so that an input of nothing but
// tick steps cannot run for seconds of real time.
constexpr unsigned kMaxTicks = 1U << 15;

// One engine, from begin() to end(). Every check the harness makes beyond the sanitizers' is here.
class Engine {
  public:
    void begin();
    void end();
    void frame(int tp, const std::uint8_t *p, std::size_t n);
    void frame_at(int tp, std::uint32_t s, std::uint32_t ns, const std::uint8_t *p, std::size_t n);
    void ticks(unsigned n);
    void setting(unsigned which, std::uint8_t value);
    // A digest of the session so far: every message transmitted, byte for byte, then the clock
    // steps, the user events and the BMCA state. Two runs of one input must agree on it.
    std::uint64_t digest() const;

  private:
    void check_transmissions(unsigned before, unsigned allowed) const;
    unsigned ticks_ = 0;
};

// What one input did, as run() leaves it: for the replay test.
struct Outcome {
    std::uint64_t digest;
    int bmca_state;            // PtpBmcaFsmState, before the engine was unregistered
    std::uint32_t syncs;       // Sync messages the slave accepted
    std::uint32_t cycles;      // Sync cycles it completed (Follow_Up received)
    std::uint32_t transmitted;
};

// One fuzz input, start to finish.
Outcome run(const std::uint8_t *data, std::size_t size);

// The same steps as Engine, each also written out as the input that repeats it.
class Recorder {
  public:
    Recorder() { engine_.begin(); }
    void frame(int tp, const std::vector<std::uint8_t> &b);
    void frame_at(int tp, std::uint32_t s, std::uint32_t ns, const std::vector<std::uint8_t> &b);
    void ticks(unsigned n);
    void setting(Setting which, std::uint8_t value);
    // Ends the engine and returns the input.
    std::vector<std::uint8_t> finish();

  private:
    void put16(std::uint16_t v);
    void put32(std::uint32_t v);
    Engine engine_;
    std::vector<std::uint8_t> out_;
};

}  // namespace ptpfuzz

#endif
