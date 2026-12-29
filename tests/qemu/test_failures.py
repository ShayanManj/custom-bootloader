"""Things that go wrong during or after an update. In every case the device
must end up running working firmware, or waiting in recovery if it has none."""

import os
import random
import struct
import unittest

from harness import Qemu, image, provision, start_request
from fwtool import DATA, DATA_CHUNK, START, Device, UpdateError


class FailedUpdates(unittest.TestCase):
    def test_corrupted_image_is_rejected_and_old_one_keeps_running(self):
        with Qemu() as q:
            dev = provision(q)
            dev.enter_bootloader()
            bad = bytearray(image("good-1.1.0-b"))
            bad[64 + 300] ^= 0x01
            with self.assertRaises(UpdateError) as cm:
                dev.upload(bytes(bad))
            self.assertEqual(str(cm.exception), "BAD_IMAGE_CRC")
            self.assertEqual(dev.hello()["states"], ("CONFIRMED", "EMPTY"))
            dev.boot()
            q.read_until(b"BOOT status=OK slot=A ver=1.0.0", timeout=3.0)
            q.read_until(b"APP v1.0.0 slot=A state=CONFIRMED", timeout=3.0)

    def test_interrupted_transfer_leaves_old_image_running(self):
        with Qemu() as q:
            dev = provision(q)
            dev.enter_bootloader()
            img = image("good-1.1.0-b")
            dev.request(START, start_request(img), timeout=10.0)
            dev.request(DATA, struct.pack("<I", 0) + img[64:64 + DATA_CHUNK])
            # The host disappears here. The bootloader gives up after its
            # idle timeout and boots what it has.
            q.read_until(b"BOOT status=OK slot=A ver=1.0.0", timeout=13.0)
            q.read_until(b"APP v1.0.0 slot=A state=CONFIRMED", timeout=3.0)
            self.assertEqual(dev.enter_bootloader()["states"], ("CONFIRMED", "EMPTY"))

    def test_reset_in_the_middle_of_a_transfer_leaves_old_image_running(self):
        with Qemu() as q:
            dev = provision(q)
            dev.enter_bootloader()
            dev.upload(image("good-1.1.0-b"))
            dev.boot()
            q.read_until(b"APP v1.1.0 slot=B state=CONFIRMED", timeout=5.0)
            # Start overwriting slot A (the fallback), then stop.
            info = dev.enter_bootloader()
            self.assertEqual(info["target"], 0)
            img = image("noconfirm-1.2.0-a")
            dev.request(START, start_request(img), timeout=10.0)
            dev.boot()
            q.read_until(b"BOOT status=OK slot=B ver=1.1.0", timeout=3.0)
            self.assertEqual(dev.enter_bootloader()["states"], ("EMPTY", "CONFIRMED"))

    def test_downgrade_is_refused_unless_forced(self):
        with Qemu() as q:
            dev = provision(q, "good-1.1.0-a")
            dev.enter_bootloader()
            with self.assertRaises(UpdateError) as cm:
                dev.upload(image("good-1.0.0-b"))
            self.assertEqual(str(cm.exception), "VERSION_REJECTED")
            with self.assertRaises(UpdateError) as cm:
                dev.upload(image("good-1.1.0-b"))
            self.assertEqual(str(cm.exception), "VERSION_REJECTED")
            dev.upload(image("good-1.0.0-b"), force=True)
            dev.boot()
            q.read_until(b"APP v1.0.0 slot=B state=CONFIRMED", timeout=5.0)

    def test_image_for_wrong_slot_is_refused(self):
        with Qemu() as q:
            dev = provision(q)
            dev.enter_bootloader()
            with self.assertRaises(UpdateError) as cm:
                dev.upload(image("good-1.1.0-a"))
            self.assertEqual(str(cm.exception), "BAD_LOAD_ADDR")
            dev.boot()
            q.read_until(b"APP v1.0.0 slot=A state=CONFIRMED", timeout=3.0)


class Rollback(unittest.TestCase):
    def test_image_that_never_confirms_is_rolled_back(self):
        with Qemu() as q:
            dev = provision(q)
            dev.enter_bootloader()
            dev.upload(image("noconfirm-1.2.0-b"))
            dev.boot()
            q.read_until(b"BOOT status=OK_TRIAL slot=B ver=1.2.0 attempts=2 reset=SOFT", timeout=3.0)
            q.read_until(b"APP v1.2.0 slot=B state=TRIAL", timeout=3.0)
            q.read_until(b"BOOT status=OK_TRIAL slot=B ver=1.2.0 attempts=1 reset=WDT", timeout=4.0)
            q.read_until(b"BOOT status=OK_TRIAL slot=B ver=1.2.0 attempts=0 reset=WDT", timeout=4.0)
            q.read_until(b"BOOT status=ROLLED_BACK slot=A ver=1.0.0 attempts=0 reset=WDT", timeout=4.0)
            q.read_until(b"APP v1.0.0 slot=A state=CONFIRMED", timeout=3.0)
            q.read_until(b"tick", timeout=3.0)

            info = dev.enter_bootloader()
            self.assertEqual(info["states"], ("CONFIRMED", "BAD"))
            self.assertEqual(info["active"], 0)
            self.assertEqual(info["target"], 1)
            self.assertEqual(info["last_boot_status"], "ROLLED_BACK")

            # The device can still be updated after a rollback.
            dev.upload(image("good-1.1.0-b"))
            dev.boot()
            q.read_until(b"APP v1.1.0 slot=B state=CONFIRMED", timeout=5.0)


class Robustness(unittest.TestCase):
    def test_garbage_on_the_line_does_not_stop_the_boot(self):
        with Qemu() as q:
            dev = provision(q)
            dev.enter_bootloader()
            dev.boot()
            rng = random.Random(1)
            noise = bytes(rng.choice((0xA5, rng.randrange(256))) for _ in range(2048))
            noise = noise.replace(b"U", b"u")       # not the "enter bootloader" command
            q.write(noise)
            q.read_until(b"APP v1.0.0 slot=A state=CONFIRMED", timeout=13.0)
            q.read_until(b"tick", timeout=3.0)
            self.assertEqual(dev.enter_bootloader()["states"], ("CONFIRMED", "EMPTY"))

    def test_blank_device_waits_in_recovery(self):
        with Qemu() as q:
            q.read_until(b"BOOT status=NO_VALID_IMAGE", timeout=3.0)
            out = q.read_available(12.0)    # longer than idle and watchdog timeouts
            self.assertNotIn(b"BOOT", out)
            dev = Device(q)
            self.assertEqual(dev.hello()["states"], ("EMPTY", "EMPTY"))
            dev.boot()                      # nothing to boot: back to recovery
            q.read_until(b"BOOT status=NO_VALID_IMAGE", timeout=3.0)
            dev.upload(image("good-1.0.0-a"))
            dev.boot()
            q.read_until(b"APP v1.0.0 slot=A state=CONFIRMED", timeout=5.0)

    def test_power_cycle_with_firmware_installed(self):
        """Metadata and images are found again by a bootloader that starts
        from scratch (same QEMU process, so flash contents persist)."""
        with Qemu() as q:
            dev = provision(q)
            for _ in range(3):
                dev.enter_bootloader()
                dev.boot()
                q.read_until(b"BOOT status=OK slot=A ver=1.0.0", timeout=3.0)
                q.read_until(b"tick", timeout=3.0)


if __name__ == "__main__":
    unittest.main()
