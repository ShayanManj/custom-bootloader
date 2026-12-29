"""Bootloader behaviour on a device with no firmware."""

import os
import unittest

from harness import BUILD, Qemu
from fwtool import Device

BOOT_ELF = os.path.join(BUILD, "boot.elf")


class BlankDevice(unittest.TestCase):
    def test_reports_no_image_and_answers_hello(self):
        with Qemu(BOOT_ELF) as q:
            line = q.read_until(b"\r\n", timeout=3.0)
            self.assertIn(b"BOOT status=NO_VALID_IMAGE slot=- ", line)
            self.assertIn(b"reset=POR", line)
            info = Device(q).hello()
        self.assertEqual(info["states"], ("EMPTY", "EMPTY"))
        self.assertEqual(info["target"], 0)
        self.assertEqual(info["last_boot_status"], "NO_VALID_IMAGE")
        self.assertEqual(info["bootloader"], "1.1.0")
        self.assertEqual(info["protocol"], 2)


if __name__ == "__main__":
    unittest.main()
