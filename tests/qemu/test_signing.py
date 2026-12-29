"""Firmware the device must refuse because it does not carry a valid
signature from the key the bootloader was built with. In every case the
image already installed must be left alone and keep running."""

import hashlib
import struct
import unittest
import zlib

from harness import Qemu, binary, image, provision
from fwtool import Device, UpdateError, generate_private_key, pack_image, split_image


def reseal(header, app):
    """What someone without the key can do to a header after changing the
    image: put the CRCs and the hash right again."""
    head = bytearray(header)
    struct.pack_into("<I", head, 20, zlib.crc32(app))
    head[24:56] = hashlib.sha256(app).digest()
    struct.pack_into("<I", head, 60, zlib.crc32(bytes(head[:60])))
    return bytes(head)


class Signatures(unittest.TestCase):
    def assert_refused(self, dev, img, reason="BAD_SIGNATURE", force=False):
        with self.assertRaises(UpdateError) as cm:
            dev.upload(img, force=force)
        self.assertEqual(str(cm.exception), reason)

    def test_image_signed_with_another_key_is_refused(self):
        with Qemu() as q:
            dev = provision(q)
            dev.enter_bootloader()
            other = generate_private_key()
            # A working application, a newer version, a different signer.
            forged = pack_image(binary("good-1.1.0-b"), (1, 1, 0), 1, other)
            self.assert_refused(dev, forged)
            self.assert_refused(dev, forged, force=True)
            self.assertEqual(dev.hello()["states"], ("CONFIRMED", "EMPTY"))
            dev.boot()
            q.read_until(b"BOOT status=OK slot=A ver=1.0.0", timeout=3.0)
            q.read_until(b"APP v1.0.0 slot=A state=CONFIRMED", timeout=3.0)

    def test_refused_image_does_not_cost_the_fallback(self):
        """With both slots in use, an update overwrites the older image.
        A forged one is turned away before that slot is erased."""
        with Qemu() as q:
            dev = provision(q)
            dev.enter_bootloader()
            dev.upload(image("good-1.1.0-b"))
            dev.boot()
            q.read_until(b"APP v1.1.0 slot=B state=CONFIRMED", timeout=5.0)
            info = dev.enter_bootloader()
            self.assertEqual((info["states"], info["target"]), (("CONFIRMED", "CONFIRMED"), 0))

            forged = pack_image(binary("noconfirm-1.2.0-a"), (1, 2, 0), 0, generate_private_key())
            self.assert_refused(dev, forged)
            info = dev.hello()
            self.assertEqual(info["states"], ("CONFIRMED", "CONFIRMED"))
            self.assertEqual(info["versions"], (0x01000000, 0x01010000))
            dev.boot()
            q.read_until(b"APP v1.1.0 slot=B state=CONFIRMED", timeout=3.0)

    def test_damaged_signature_is_refused(self):
        with Qemu() as q:
            dev = provision(q)
            dev.enter_bootloader()
            bad = bytearray(image("good-1.1.0-b"))
            bad[-10] ^= 0x01
            self.assert_refused(dev, bytes(bad))
            self.assert_refused(dev, bytes(bad[:-64]) + bytes(64))
            # The untouched image is still welcome.
            dev.upload(image("good-1.1.0-b"))
            dev.boot()
            q.read_until(b"APP v1.1.0 slot=B state=CONFIRMED", timeout=5.0)

    def test_modified_application_with_repaired_checksums_is_refused(self):
        """Enough to fool a bootloader that only checks CRCs."""
        with Qemu() as q:
            dev = provision(q)
            dev.enter_bootloader()
            header, app, signature = split_image(image("good-1.1.0-b"))
            patched = bytearray(app)
            patched[300] ^= 0x01
            patched = bytes(patched)
            self.assert_refused(dev, reseal(header, patched) + patched + signature)
            dev.boot()
            q.read_until(b"APP v1.0.0 slot=A state=CONFIRMED", timeout=3.0)

    def test_old_image_relabelled_as_new_is_refused(self):
        """The downgrade check alone would accept this: the header claims
        version 9.0.0. The version is part of what is signed."""
        with Qemu() as q:
            dev = provision(q, "good-1.1.0-a")
            dev.enter_bootloader()
            header, app, signature = split_image(image("good-1.0.0-b"))
            head = bytearray(header)
            struct.pack_into("<I", head, 8, 0x09000000)
            self.assert_refused(dev, reseal(head, app) + app + signature)
            # Unchanged, it is a genuine image, and only the version rule stops it.
            self.assert_refused(dev, image("good-1.0.0-b"), reason="VERSION_REJECTED")
            dev.boot()
            q.read_until(b"APP v1.1.0 slot=A state=CONFIRMED", timeout=3.0)

    def test_blank_device_in_recovery_takes_only_signed_firmware(self):
        with Qemu() as q:
            q.read_until(b"BOOT status=NO_VALID_IMAGE", timeout=3.0)
            dev = Device(q)
            dev.hello()
            forged = pack_image(binary("good-1.0.0-a"), (1, 0, 0), 0, generate_private_key())
            self.assert_refused(dev, forged)
            dev.boot()
            q.read_until(b"BOOT status=NO_VALID_IMAGE", timeout=3.0)
            dev.upload(image("good-1.0.0-a"))
            dev.boot()
            q.read_until(b"APP v1.0.0 slot=A state=CONFIRMED", timeout=5.0)


if __name__ == "__main__":
    unittest.main()
