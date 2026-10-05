"""Checks the QEMU machine properties the bootloader relies on."""

import os
import unittest

from harness import BUILD, Qemu


class PlatformProbe(unittest.TestCase):
    def test_flash_is_writable_persistent_and_watchdog_resets(self):
        with Qemu(os.path.join(BUILD, "probe.elf")) as q:
            out = q.read_until(b"DONE", timeout=10.0)
        positions = [out.find(t) for t in (b"W=OK", b"P=OK", b"WDT=OK", b"DONE")]
        self.assertNotIn(-1, positions, out)
        self.assertEqual(positions, sorted(positions), out)


if __name__ == "__main__":
    unittest.main()
