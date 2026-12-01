// The seed corpus of a fuzz target, written by a program rather than by hand.
//
// A seed is a fuzz input that already reaches somewhere -- the engine slaved to a master, a frame
// with its timestamp -- so that the fuzzer starts from there rather than rediscovering it. Each
// target's seeds are built in C++ from the same helpers its tests use, which keeps them readable
// and lets them follow a change to the harness's input format. The files are committed, because
// they are the corpus the target's regression test replays; the generator writes them, and a test
// checks that what is committed is still exactly what it writes.
//
//   bazel run //<package>:<target>_seeds      rewrite the committed seeds
//   bazel test //<package>:<target>_seeds_test   fail if they have drifted
//
// tools/fuzz/defs.bzl declares both, with the arguments below.
#ifndef TOOLS_FUZZ_SEEDS_H
#define TOOLS_FUZZ_SEEDS_H

#include <cstdint>
#include <string>
#include <vector>

namespace fuzz {

struct Seed {
    std::string name;  // the file name: what the seed exercises, in a few words
    std::vector<std::uint8_t> bytes;
};

// --write <dir>: replace the seeds in <dir>, a path relative to the workspace when run with
//                `bazel run`, and say what changed.
// --check <dir>: exit non-zero, naming each difference, unless <dir> holds exactly these seeds.
int seeds_main(int argc, char **argv, const std::vector<Seed> &seeds);

}  // namespace fuzz

#endif  // TOOLS_FUZZ_SEEDS_H
