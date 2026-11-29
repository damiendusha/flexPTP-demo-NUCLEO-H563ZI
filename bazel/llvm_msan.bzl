"""The host C/C++ toolchain for --config=msan: clang, trimmed, with an MSan-instrumented libc++.

GCC has no MemorySanitizer, so that one configuration compiles the host build with clang instead,
through toolchains_llvm. This rule is the LLVM distribution toolchains_llvm is pointed at, as its
toolchain_root. Phase 6 of docs/static_analysis_plan.md.

Two things toolchains_llvm would otherwise do itself, each done differently here:

- The distribution is trimmed. The LLVM release unpacks to 12 GB, nearly all of it tools this
  project does not run (MLIR, flang, lldb, libclang), each statically linked. This unpacks the
  1.3 GB a C/C++ toolchain needs from the same tarball and checksum //bazel:clang_tidy.bzl already
  pins: the compiler, the linker and the binutils, the files toolchains_llvm's generated toolchain
  names in every action's inputs (clang-format, clang-tidy, clangd and llvm-cov among them), clang's
  resource directory with compiler-rt, and libc++'s headers and archives. The BUILD file is
  toolchains_llvm's own template for a distribution, read from the module, so it cannot drift from
  the version in use.

- The instrumented libc++ is built here, at fetch time, rather than downloaded. MSan reports
  everything that flows through uninstrumented code, so the C++ standard library must be built
  with it too, and there is no official prebuilt. libc++, libc++abi and libunwind are built from
  the same release's source, by the clang just unpacked, with the recipe toolchains_llvm
  documents, into libcxx-msan/ -- where its msan feature looks. About 30 s on 8 cores; it needs
  cmake and ninja on the host. libunwind is too low-level to instrument, and toolchains_llvm says
  to use the distribution's own: it replaces the one built.

The release's lld is not used, here or by the toolchain: it is linked against libxml2.so.2 and
ICU 74, which a current Ubuntu (26.04, CI's image) no longer has, and fails to start. The
libraries built here are archives, so only CMake's checks link, with the host's ld, clang's
default; the toolchain links with mold (MODULE.bazel).

Only --config=msan resolves this toolchain, so nothing else fetches it.
"""

# Every binary toolchains_llvm's distribution BUILD template and generated toolchain refer to,
# with the targets of those that are symlinks.
_TOOLS = [
    "clang",
    "clang++",
    "clang-22",
    "clang-apply-replacements",
    "clang-cpp",
    "clang-format",
    "clang-scan-deps",
    "clang-tidy",
    "clangd",
    "ld.lld",
    "ld64.lld",
    "lld",
    "llvm-ar",
    "llvm-as",
    "llvm-cov",
    "llvm-dwp",
    "llvm-install-name-tool",
    "llvm-nm",
    "llvm-objcopy",
    "llvm-objdump",
    "llvm-profdata",
    "llvm-ranlib",
    "llvm-readelf",
    "llvm-readobj",
    "llvm-strip",
    "llvm-symbolizer",
    "wasm-ld",
]

# What the runtimes build reads of the source tree: 170 MB of its 1.5 GB. libc++ 22 includes LLVM
# libc's shared headers for its floating-point parsing.
_SOURCE_DIRS = [
    "cmake",
    "libc",
    "libcxx",
    "libcxxabi",
    "libunwind",
    "llvm/cmake",
    "llvm/utils/llvm-lit",
    "runtimes",
    "third-party",
]

_TRIPLE = "x86_64-unknown-linux-gnu"

def _run(rctx, what, args, environment = {}):
    result = rctx.execute(args, timeout = 1800, environment = environment)
    if result.return_code != 0:
        fail("{} failed ({}):\n{}\n{}".format(what, result.return_code, result.stdout[-4000:], result.stderr[-4000:]))

def _tool(rctx, name):
    path = rctx.which(name)
    if not path:
        fail("--config=msan builds an instrumented libc++ when it is first fetched, and needs {} on PATH".format(name))
    return path

def _llvm_msan_toolchain_impl(rctx):
    version = rctx.attr.version
    major = version.split(".")[0]
    release = "https://github.com/llvm/llvm-project/releases/download/llvmorg-{}/".format(version)

    # The toolchain.
    top = "LLVM-{}-Linux-X64".format(version)
    rctx.report_progress("Unpacking clang from " + top)
    rctx.download(url = release + top + ".tar.xz", output = "llvm.tar.xz", sha256 = rctx.attr.sha256)
    members = [top + "/bin/" + tool for tool in _TOOLS] + [
        top + "/include/c++/*",
        top + "/include/" + _TRIPLE + "/*",
        top + "/lib/clang/" + major + "/*",
        top + "/lib/" + _TRIPLE + "/libc++*",
        top + "/lib/" + _TRIPLE + "/libunwind*",
    ]
    _run(rctx, "Unpacking " + top, ["tar", "-xJf", "llvm.tar.xz", "--strip-components=1", "--wildcards"] + members)
    rctx.delete("llvm.tar.xz")

    # The instrumented libc++.
    source = "llvm-project-{}.src".format(version)
    rctx.report_progress("Building an MSan-instrumented libc++ from " + source)
    rctx.download(url = release + source + ".tar.xz", output = "source.tar.xz", sha256 = rctx.attr.source_sha256)
    _run(rctx, "Unpacking " + source, ["tar", "-xJf", "source.tar.xz"] + [source + "/" + d for d in _SOURCE_DIRS])
    rctx.delete("source.tar.xz")
    root = str(rctx.path("."))
    configure = [
        _tool(rctx, "cmake"),
        "-G",
        "Ninja",
        "-DCMAKE_MAKE_PROGRAM=" + str(_tool(rctx, "ninja")),
        "-S",
        source + "/runtimes",
        "-B",
        "libcxx-build",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_C_COMPILER={}/bin/clang".format(root),
        "-DCMAKE_CXX_COMPILER={}/bin/clang++".format(root),
        "-DCMAKE_INSTALL_PREFIX={}/libcxx-msan".format(root),
        "-DLLVM_ENABLE_RUNTIMES=libcxx;libcxxabi;libunwind",
        "-DLLVM_USE_SANITIZER=MemoryWithOrigins",
        "-DLLVM_ENABLE_PIC=ON",
        # Static, as toolchains_llvm links them: -l:libc++.a -l:libc++abi.a -l:libunwind.a.
        "-DLIBCXX_ENABLE_SHARED=OFF",
        "-DLIBCXXABI_ENABLE_SHARED=OFF",
        "-DLIBUNWIND_ENABLE_SHARED=OFF",
        "-DLIBCXX_INCLUDE_BENCHMARKS=OFF",
        "-DLIBCXX_INCLUDE_TESTS=OFF",
        "-DLIBCXXABI_INCLUDE_TESTS=OFF",
        "-DLIBUNWIND_INCLUDE_TESTS=OFF",
    ]

    # CMake starts its flags from these: a CXXFLAGS in the user's environment must not reach it.
    clean = {name: "" for name in ["CFLAGS", "CXXFLAGS", "CPPFLAGS", "LDFLAGS"]}
    _run(rctx, "Configuring libc++", configure, environment = clean)
    _run(rctx, "Building libc++", [str(_tool(rctx, "ninja")), "-C", "libcxx-build", "install"], environment = clean)
    rctx.delete("libcxx-build")
    rctx.delete(source)
    _run(rctx, "Replacing libunwind", ["cp", "lib/{}/libunwind.a".format(_TRIPLE), "libcxx-msan/lib/libunwind.a"])

    rctx.template(
        "BUILD.bazel",
        Label("@toolchains_llvm//toolchain:BUILD.llvm_repo.tpl"),
        {"{LLVM_VERSION}": major},
        executable = False,
    )

llvm_msan_toolchain = repository_rule(
    implementation = _llvm_msan_toolchain_impl,
    attrs = {
        "version": attr.string(mandatory = True),
        "sha256": attr.string(mandatory = True, doc = "Of the release's Linux x86-64 tarball."),
        "source_sha256": attr.string(mandatory = True, doc = "Of the release's llvm-project source tarball."),
    },
    doc = "A trimmed LLVM release, with an MSan-instrumented libc++ under libcxx-msan/, for toolchains_llvm's toolchain_root.",
)
