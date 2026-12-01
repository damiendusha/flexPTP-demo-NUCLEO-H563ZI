"""The classification in check_warning_scope.py, on synthetic aquery actions. Getting it wrong
fails nothing on its own -- a hole would simply be called vendored, or assembly, and pass -- so
the rules are pinned here."""
import unittest

import check_warning_scope as cws

ARM = "external/+http_archive+arm_gnu_toolchain/bin/arm-none-eabi-gcc"
HOST = "/usr/bin/gcc"
BOARD_OK = ["-Wall", "-Wextra", "-Werror"]


def action(compiler, src, *flags):
    return {"arguments": [compiler, *flags, "-c", src, "-o", "x.o"]}


class Holes(unittest.TestCase):
    def test_a_first_party_board_compile_with_the_gate_is_fine(self):
        self.assertEqual(cws.holes([action(ARM, "projects/p/main.c", *BOARD_OK)]), [])

    def test_minus_w_is_a_hole_whatever_else_is_there(self):
        """The flexptp_library() case: the features' -Werror and a -w on the same line."""
        (hole,) = cws.holes([action(ARM, "projects/p/nsd.c", *BOARD_OK, "-w")])
        self.assertIn("-w", hole[1])

    def test_a_board_compile_missing_werror_is_a_hole(self):
        (hole,) = cws.holes([action(ARM, "projects/p/main.c", "-Wall", "-Wextra")])
        self.assertIn("-Werror", hole[1])

    def test_the_host_needs_wall_wextra_and_no_minus_w(self):
        self.assertEqual(cws.holes([action(HOST, "projects/p/test/t.cc", "-Wall", "-Wextra")]), [])
        self.assertEqual(len(cws.holes([action(HOST, "patches/flexptp/test/fake_port.c", "-Wall", "-Wextra", "-w")])), 1)
        (hole,) = cws.holes([action(HOST, "projects/p/test/t.cc", "-Wall")])
        self.assertIn("-Wextra", hole[1])
        self.assertNotIn("-Werror", hole[1], "the host is not asked for -Werror")

    def test_vendored_is_not_checked(self):
        self.assertEqual(cws.holes([
            action(ARM, "external/+vendored+netxduo/common/src/nx_ip.c", "-w"),
            action(ARM, "third_party/CMSIS/CMSIS_RTOS_V2/cmsis_os2_freertos.c", "-w"),
            action(ARM, "external/+vendored+threadx/ports/cortex_m33/gnu/src/tx_thread_schedule.S", "-w"),
            action(ARM, next(iter(cws.IN_TREE_VENDORED)), "-w"),
        ]), [])

    def test_a_source_generated_in_another_repository_is_vendored(self):
        """hermetic-llvm's glibc stubs, which the fuzzers' query reaches; but not a source
        generated in this one."""
        self.assertEqual(cws.holes([
            action(HOST, "bazel-out/k8-opt-exec-ST-ac9583ec2c69/bin/external/llvm+/runtimes/glibc/build/c.s"),
        ]), [])
        self.assertEqual(len(cws.holes([action(HOST, "bazel-out/k8-fastbuild/bin/projects/p/gen.c")])), 1)

    def test_first_party_assembly_needs_the_assembler_fatal_too(self):
        """The startup code: the C flags for its #if lines, and the assembler's warnings fatal."""
        self.assertEqual(cws.holes([action(ARM, "projects/p/startup/startup.s", *BOARD_OK, "-Wa,--fatal-warnings")]), [])
        (hole,) = cws.holes([action(ARM, "projects/p/startup/startup.s", *BOARD_OK)])
        self.assertIn("-Wa,--fatal-warnings", hole[1])
        (hole,) = cws.holes([action(ARM, "projects/p/startup/tx_initialize_low_level.S")])
        self.assertIn("-Werror", hole[1])
        self.assertEqual(cws.holes([action(ARM, "projects/p/main.c", *BOARD_OK)]), [],
                         "C does not need the assembler's flag")

    def test_a_first_party_file_with_a_vendored_looking_name_is_still_checked(self):
        """Only the exact in-tree paths are exempt, not anything under the same directory."""
        self.assertEqual(len(cws.holes([action(ARM, "projects/p/lwip_port/mine.c", "-w")])), 1)


if __name__ == "__main__":
    unittest.main()
