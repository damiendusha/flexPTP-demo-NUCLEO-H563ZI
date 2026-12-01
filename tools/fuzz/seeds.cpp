#include "seeds.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>

namespace fuzz {

namespace {

namespace fs = std::filesystem;

std::vector<std::uint8_t> read_file(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

bool valid_name(const std::string &name) {
    if (name.empty() || name[0] == '.') {
        return false;
    }
    for (const char c : name) {
        const bool ok = ((c >= 'a') && (c <= 'z')) || ((c >= '0') && (c <= '9')) || (c == '_') || (c == '-');
        if (!ok) {
            return false;
        }
    }
    return true;
}

int check(const fs::path &dir, const std::vector<Seed> &seeds) {
    int problems = 0;
    std::set<std::string> expected;
    for (const Seed &s : seeds) {
        expected.insert(s.name);
        const fs::path p = dir / s.name;
        if (!fs::exists(p)) {
            std::cerr << "missing: " << p.string() << "\n";
            problems++;
        } else if (read_file(p) != s.bytes) {
            std::cerr << "differs: " << p.string() << "\n";
            problems++;
        }
    }
    if (fs::is_directory(dir)) {
        for (const auto &entry : fs::directory_iterator(dir)) {
            if (expected.count(entry.path().filename().string()) == 0U) {
                std::cerr << "not written by the generator: " << entry.path().string() << "\n";
                problems++;
            }
        }
    }
    if (problems > 0) {
        std::cerr << problems << " difference(s) between the committed seeds and the generator's.\n"
                  << "Rewrite them with `bazel run` on this target's _seeds binary.\n";
        return 1;
    }
    std::cout << seeds.size() << " seeds, as generated\n";
    return 0;
}

int write(const fs::path &dir, const std::vector<Seed> &seeds) {
    fs::create_directories(dir);
    std::set<std::string> names;
    for (const Seed &s : seeds) {
        names.insert(s.name);
    }
    for (const auto &entry : fs::directory_iterator(dir)) {
        const std::string name = entry.path().filename().string();
        if (names.count(name) == 0U) {
            fs::remove(entry.path());
            std::cout << "removed  " << name << "\n";
        }
    }
    for (const Seed &s : seeds) {
        const fs::path p = dir / s.name;
        const bool existed = fs::exists(p);
        if (existed && (read_file(p) == s.bytes)) {
            continue;
        }
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(s.bytes.data()), static_cast<std::streamsize>(s.bytes.size()));
        std::cout << (existed ? "rewrote  " : "wrote    ") << s.name << " (" << s.bytes.size() << " bytes)\n";
    }
    std::cout << seeds.size() << " seeds in " << dir.string() << "\n";
    return 0;
}

}  // namespace

int seeds_main(int argc, char **argv, const std::vector<Seed> &seeds) {
    if ((argc != 3) || ((std::strcmp(argv[1], "--write") != 0) && (std::strcmp(argv[1], "--check") != 0))) {
        std::cerr << "usage: " << argv[0] << " --write|--check <dir>\n";
        return 2;
    }
    std::set<std::string> names;
    for (const Seed &s : seeds) {
        if (!valid_name(s.name) || !names.insert(s.name).second) {
            std::cerr << "bad or repeated seed name: '" << s.name << "'\n";
            return 2;
        }
    }
    fs::path dir = argv[2];
    if (std::strcmp(argv[1], "--check") == 0) {
        return check(dir, seeds);
    }
    // Under `bazel run` the working directory is the runfiles tree; the seeds belong in the
    // source tree, which Bazel names in this variable.
    const char *workspace = std::getenv("BUILD_WORKSPACE_DIRECTORY");
    if (dir.is_relative() && (workspace != nullptr)) {
        dir = fs::path(workspace) / dir;
    }
    return write(dir, seeds);
}

}  // namespace fuzz
