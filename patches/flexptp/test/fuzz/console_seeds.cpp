// Seeds for console_fuzz: sessions typed at the console. The first byte of each is how many bytes
// each receive interrupt delivers; the rest is what a user, or a terminal, sends.
#include <cstdint>
#include <string>
#include <vector>

#include "seeds.h"

namespace {

std::vector<std::uint8_t> typed(std::uint8_t chunk, const std::string &keys) {
    std::vector<std::uint8_t> b{static_cast<std::uint8_t>(chunk - 1U)};
    b.insert(b.end(), keys.begin(), keys.end());
    return b;
}

}  // namespace

int main(int argc, char **argv) {
    std::vector<fuzz::Seed> seeds;
    // help, and the commands that only print
    seeds.push_back({"help_and_info", typed(4, "?\rhelp\rptp info\rptp profile\rptp tlv\rptp period sync\rtime\rtime ns\r")});
    // the settings, each with a value: the number parsing behind them
    seeds.push_back({"settings_with_numbers",
                     typed(16, "ptp domain 3\rptp addend 3435973837\rptp period sync -2\r"
                               "ptp period delreq match\rptp period delreq matched\rptp period ann 4\r"
                               "ptp priority 100 128\rptp coarse 1000000\rptp servo offset -150\rptp pflags 3\r")});
    // the transport, the delay mechanism, the profiles and the TLV chains
    seeds.push_back({"profiles_and_transport",
                     typed(8, "ptp transport 802.3\rptp delmech p2p\rptp profile preset gPTP\r"
                              "ptp tlv preset gptp\rptp tlv unload\rptp transpec def\rptp transpec gPTP\r"
                              "ptp profile preset default\rptp transport ipv4\rptp reset\r")});
    // preferring a master by clock identity
    seeds.push_back({"prefer_a_master", typed(8, "ptp master prefer 00a0c9fffe2621e4\rptp master unprefer\r")});
    // the logs, switched on and off
    seeds.push_back({"logs", typed(8, "ptp log def on\rptp log ts on\rptp log bmca on\rptp log info off\r")});
    // the line editor: backspace, delete, the arrow keys over the history, and the history command
    seeds.push_back({"line_editing",
                     typed(1, "ptp infx\x08o\rptp domain 1\r\x1b[A\x1b[A\x1b[B\r\x7f\x7fhist\rhist\r   ptp info   \r")});
    // escape sequences of every length a terminal sends: a function key, a bracketed paste, a
    // cursor report, and one that never ends
    seeds.push_back({"escape_sequences",
                     typed(3, "\x1b[15~\x1b[200~ptp info\x1b[201~\r\x1b[24;80R\x1bOA\x1b[1;5C\r"
                              "\x1b[99999999999999999999\r")});
    // the limits: a full-length line, a token of exactly the maximum length and one past it, more
    // tokens than a command can hold
    seeds.push_back({"lines_at_their_limits",
                     typed(16, std::string(191, 'x') + "\rptp " + std::string(31, 'a') + " " + std::string(33, 'b') +
                                   "\rptp a b c d e f g h i j k l m n o p q r s t\r")});
    return fuzz::seeds_main(argc, argv, seeds);
}
