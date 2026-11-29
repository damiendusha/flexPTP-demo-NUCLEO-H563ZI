"""clang-tidy, and only clang-tidy, from a pinned LLVM release.

The LLVM release is 1.9 GB and unpacks to 12 GB, nearly all of it tools this project does not run
-- each statically linked, at about 180 MB apiece. clang-tidy needs two parts of it: its own binary,
which links nothing of LLVM's dynamically, and clang's builtin headers (stddef.h, stdint.h,
arm_acle.h), which it finds at ../lib/clang/<major>/include beside itself. This unpacks those two,
about 200 MB, from the same tarball and checksum toolchains_llvm pins for the release. Phase 4 of
docs/static_analysis_plan.md. Phase 6's MSan toolchain, //bazel:llvm_msan.bzl, unpacks a larger
part of the same tarball, for toolchains_llvm.
"""

def _clang_tidy_release_impl(rctx):
    top = "LLVM-{}-Linux-X64".format(rctx.attr.version)
    rctx.download(
        url = "https://github.com/llvm/llvm-project/releases/download/llvmorg-{}/{}.tar.xz".format(rctx.attr.version, top),
        output = "llvm.tar.xz",
        sha256 = rctx.attr.sha256,
    )
    major = rctx.attr.version.split(".")[0]
    members = [top + "/bin/clang-tidy", top + "/lib/clang/" + major + "/include"]
    result = rctx.execute(["tar", "-xJf", "llvm.tar.xz", "--strip-components=1"] + members, timeout = 1800)
    if result.return_code != 0:
        fail("unpacking clang-tidy from {}: {}".format(top, result.stderr))
    rctx.delete("llvm.tar.xz")
    rctx.file("BUILD.bazel", """\
exports_files(["bin/clang-tidy"], visibility = ["//visibility:public"])

# clang-tidy reads these from beside its binary, not from a flag; declared so that they are
# inputs to every lint action rather than files it happens to find.
filegroup(
    name = "resource_headers",
    srcs = glob(["lib/clang/*/include/**"]),
    visibility = ["//visibility:public"],
)
""")

clang_tidy_release = repository_rule(
    implementation = _clang_tidy_release_impl,
    attrs = {
        "version": attr.string(mandatory = True),
        "sha256": attr.string(mandatory = True),
    },
    doc = "bin/clang-tidy and clang's builtin headers from an LLVM release's Linux x86-64 tarball.",
)
