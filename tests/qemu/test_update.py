"""Installing and updating firmware over the UART."""

import unittest

from harness import Qemu, image, provision
from fwtool import Device


class Update(unittest.TestCase):
    def test_first_image_boots_on_trial_then_confirms(self):
        with Qemu() as q:
            q.read_until(b"status=NO_VALID_IMAGE", timeout=3.0)
            dev = Device(q)
            dev.upload(image("good-1.0.0-a"))
            self.assertEqual(dev.hello()["states"], ("NEW", "EMPTY"))
            dev.boot()
            q.read_until(b"BOOT status=OK_TRIAL slot=A ver=1.0.0 attempts=2", timeout=3.0)
            q.read_until(b"APP v1.0.0 slot=A state=TRIAL", timeout=3.0)
            q.read_until(b"BOOT status=OK slot=A ver=1.0.0 attempts=0 reset=SOFT", timeout=3.0)
            q.read_until(b"APP v1.0.0 slot=A state=CONFIRMED", timeout=3.0)
            q.read_until(b"tick", timeout=3.0)

    def test_update_goes_to_other_slot_and_becomes_active(self):
        with Qemu() as q:
            dev = provision(q)
            info = dev.enter_bootloader()
            self.assertEqual(info["states"], ("CONFIRMED", "EMPTY"))
            self.assertEqual(info["target"], 1)
            dev.upload(image("good-1.1.0-b"))
            dev.boot()
            q.read_until(b"BOOT status=OK_TRIAL slot=B ver=1.1.0", timeout=3.0)
            q.read_until(b"APP v1.1.0 slot=B state=CONFIRMED", timeout=5.0)
            q.read_until(b"tick", timeout=3.0)

            info = dev.enter_bootloader()
            self.assertEqual(info["states"], ("CONFIRMED", "CONFIRMED"))
            self.assertEqual(info["active"], 1)
            self.assertEqual(info["target"], 0)
            self.assertEqual(info["versions"], (0x01000000, 0x01010000))
            self.assertEqual(info["last_boot_status"], "OK")

    def test_running_application_keeps_running_without_host(self):
        with Qemu() as q:
            provision(q)
            out = q.read_available(4.0)     # twice the watchdog timeout
            self.assertNotIn(b"BOOT", out)
            self.assertGreaterEqual(out.count(b"tick"), 3)


if __name__ == "__main__":
    unittest.main()
