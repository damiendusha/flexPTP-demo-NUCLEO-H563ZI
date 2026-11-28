"""The command rewriting in vendored_warnings.py. A -w left behind would report nothing and look
like clean vendored code, so that case is pinned."""
import unittest

import vendored_warnings as vw

GCC = "external/+http_archive+arm_gnu_toolchain/bin/arm-none-eabi-gcc"


class Unsilenced(unittest.TestCase):
    def test_minus_w_and_the_outputs_go_and_the_warnings_come(self):
        cmd = vw.unsilenced([GCC, "-mthumb", "-w", "-MD", "-MF", "x.d", "-c", "nx_ip.c", "-o", "x.o"])
        self.assertNotIn("-w", cmd)
        for gone in ("-MD", "-MF", "x.d", "x.o"):
            self.assertNotIn(gone, cmd)
        self.assertEqual(cmd[:4], [GCC, "-mthumb", "-c", "nx_ip.c"])
        self.assertEqual(cmd[-5:], ["-Wall", "-Wextra", "-Wno-unused-parameter", "-o", "/dev/null"])

    def test_every_minus_w_goes(self):
        """A library can carry -w in its own copts and again from a feature."""
        self.assertNotIn("-w", vw.unsilenced([GCC, "-w", "-c", "a.c", "-w", "-o", "a.o"]))

    def test_other_w_flags_stay(self):
        cmd = vw.unsilenced([GCC, "-Wno-error", "-c", "a.c", "-o", "a.o"])
        self.assertIn("-Wno-error", cmd)


if __name__ == "__main__":
    unittest.main()
