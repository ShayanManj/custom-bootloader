"""Host tool tests that need no device, including checks that its constants
agree with the firmware headers."""

import contextlib
import hashlib
import io
import os
import re
import struct
import sys
import tempfile
import unittest
import zlib

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import fwtool  # noqa: E402

KEY = fwtool.generate_private_key()


def read(path):
    with open(os.path.join(ROOT, path)) as f:
        return f.read()


class Packaging(unittest.TestCase):
    def test_header_fields(self):
        app = bytes(range(200))
        image = fwtool.pack_image(app, (1, 2, 3), 1, KEY)
        self.assertEqual(len(image), 64 + len(app) + 64)
        magic, hver, flags, version, size, load, crc = struct.unpack_from("<IHHIIII", image)
        self.assertEqual(magic, 0x424F4F54)
        self.assertEqual((hver, flags), (2, 0))
        self.assertEqual(version, 0x01020003)
        self.assertEqual(size, 200)
        self.assertEqual(load, 0x00050000)
        self.assertEqual(crc, zlib.crc32(app))
        self.assertEqual(image[24:56], hashlib.sha256(app).digest())
        self.assertEqual(image[56:60], bytes(4))
        self.assertEqual(struct.unpack_from("<I", image, 60)[0], zlib.crc32(image[:60]))
        self.assertEqual(image[64:-64], app)
        self.assertEqual(fwtool.split_image(image), (image[:64], app, image[-64:]))

    def test_image_info_reads_back_version_and_slot(self):
        image = fwtool.pack_image(b"\0" * 16, (2, 0, 1), 0, KEY)
        self.assertEqual(fwtool.image_info(image), (0x02000001, 0))
        with self.assertRaises(ValueError):
            fwtool.image_info(image[:-1])
        with self.assertRaises(ValueError):
            fwtool.image_info(b"not an image" * 20)

    def test_image_in_the_old_format_is_refused_with_a_reason(self):
        old = bytearray(fwtool.pack_image(b"\0" * 16, (1, 0, 0), 0, KEY))
        struct.pack_into("<H", old, 4, 1)
        with self.assertRaises(ValueError) as cm:
            fwtool.image_info(bytes(old))
        self.assertIn("pack it again", str(cm.exception))

    def test_rejects_application_that_does_not_fit(self):
        with self.assertRaises(ValueError):
            fwtool.pack_image(b"", (1, 0, 0), 0, KEY)
        with self.assertRaises(ValueError):
            fwtool.pack_image(b"\0" * (0x40000 - 511), (1, 0, 0), 0, KEY)

    def test_version_parsing(self):
        self.assertEqual(fwtool.parse_version("1.10.300"), (1, 10, 300))
        self.assertEqual(fwtool.format_version(0x010A012C), "1.10.300")
        for bad in ("1.0", "1.0.0.0", "256.0.0", "a.b.c"):
            with self.assertRaises(ValueError):
                fwtool.parse_version(bad)


def verifies(public_key, image):
    """True if the image's signature is a valid one of its header."""
    header, _, signature = fwtool.split_image(image)
    r = int.from_bytes(signature[:32], "big")
    s = int.from_bytes(signature[32:], "big")
    try:
        public_key.verify(utils.encode_dss_signature(r, s), header, ec.ECDSA(hashes.SHA256()))
    except InvalidSignature:
        return False
    return True


class Signing(unittest.TestCase):
    def test_signature_is_over_the_header_and_verifies(self):
        image = fwtool.pack_image(bytes(range(200)), (1, 2, 3), 0, KEY)
        self.assertTrue(verifies(KEY.public_key(), image))

    def test_signature_does_not_verify_with_another_key(self):
        image = fwtool.pack_image(bytes(range(200)), (1, 2, 3), 0, KEY)
        self.assertFalse(verifies(fwtool.generate_private_key().public_key(), image))

    def test_signature_covers_every_header_field(self):
        image = fwtool.pack_image(bytes(range(200)), (1, 2, 3), 0, KEY)
        for offset in range(0, 64, 4):
            changed = bytearray(image)
            changed[offset] ^= 0x01
            self.assertFalse(verifies(KEY.public_key(), bytes(changed)), offset)

    def test_public_key_source_holds_x_then_y(self):
        source = fwtool.public_key_c_source(KEY.public_key())
        self.assertIn("const uint8_t image_pubkey[IMAGE_PUBKEY_SIZE]", source)
        raw = bytes(int(b, 16) for b in re.findall(r"0x([0-9A-F]{2})", source))
        numbers = KEY.public_key().public_numbers()
        self.assertEqual(raw, numbers.x.to_bytes(32, "big") + numbers.y.to_bytes(32, "big"))

    def test_key_files(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "key.pem")
            quiet = io.StringIO()
            with contextlib.redirect_stdout(quiet), contextlib.redirect_stderr(quiet):
                self.assertEqual(fwtool.main(["keygen", "-o", path]), 0)
                self.assertEqual(os.stat(path).st_mode & 0o777, 0o600)
                with open(path, "rb") as f:
                    first = f.read()
                # An existing key is never replaced.
                self.assertEqual(fwtool.main(["keygen", "-o", path]), 1)
            with open(path, "rb") as f:
                self.assertEqual(f.read(), first)

            key = fwtool.load_private_key(path)
            expected = fwtool.public_key_bytes(key.public_key())
            self.assertEqual(fwtool.public_key_bytes(fwtool.load_public_key(path)), expected)

            # The bootloader build needs only the public half.
            public = os.path.join(d, "public.pem")
            with open(public, "wb") as f:
                f.write(key.public_key().public_bytes(
                    serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo))
            self.assertEqual(fwtool.public_key_bytes(fwtool.load_public_key(public)), expected)
            with self.assertRaises(ValueError):
                fwtool.load_private_key(public)

    def test_key_on_another_curve_is_refused(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "p384.pem")
            with open(path, "wb") as f:
                f.write(fwtool.private_key_pem(ec.generate_private_key(ec.SECP384R1())))
            with self.assertRaises(ValueError):
                fwtool.load_private_key(path)


class Framing(unittest.TestCase):
    def test_crc16_check_value(self):
        self.assertEqual(fwtool.crc16(b"123456789"), 0x29B1)

    def test_frame_layout(self):
        frame = fwtool.encode_frame(fwtool.HELLO, 7)
        self.assertEqual(frame[:5], bytes([0xA5, 1, 7, 0, 0]))
        self.assertEqual(struct.unpack("<H", frame[5:])[0], fwtool.crc16(frame[1:5]))

    def test_extracts_frames_from_between_log_text(self):
        ack = fwtool.encode_frame(fwtool.ACK, 3, b"\x01\x02\x03\x04")
        nack = fwtool.encode_frame(fwtool.NACK, 4, struct.pack("<I", 0x14))
        buf = bytearray(b"BOOT status=OK\r\n" + ack + b"tick\r\n" + nack)
        self.assertEqual(fwtool.extract_frame(buf), (fwtool.ACK, 3, b"\x01\x02\x03\x04"))
        self.assertEqual(fwtool.extract_frame(buf), (fwtool.NACK, 4, struct.pack("<I", 0x14)))
        self.assertIsNone(fwtool.extract_frame(buf))

    def test_incomplete_frame_is_kept_until_the_rest_arrives(self):
        frame = fwtool.encode_frame(fwtool.ACK, 9, b"abcd")
        buf = bytearray(frame[:6])
        self.assertIsNone(fwtool.extract_frame(buf))
        buf += frame[6:]
        self.assertEqual(fwtool.extract_frame(buf), (fwtool.ACK, 9, b"abcd"))

    def test_damaged_frame_is_skipped(self):
        bad = bytearray(fwtool.encode_frame(fwtool.ACK, 1, b"abcd"))
        bad[6] ^= 0xFF
        good = fwtool.encode_frame(fwtool.ACK, 2)
        buf = bytearray(bytes(bad) + good)
        self.assertEqual(fwtool.extract_frame(buf), (fwtool.ACK, 2, b""))


class FakeDevice:
    """Transport that answers requests with scripted replies."""

    def __init__(self, replies):
        self.replies = list(replies)    # each: None (silence) or (type, payload)
        self.sent = []
        self.pending = b""

    def write(self, data):
        self.sent.append(data)
        reply = self.replies.pop(0) if self.replies else None
        if reply is not None:
            self.pending += fwtool.encode_frame(reply[0], data[2], reply[1])

    def read(self, timeout):
        data, self.pending = self.pending, b""
        return data


class Requests(unittest.TestCase):
    def test_request_is_resent_after_silence(self):
        t = FakeDevice([None, None, (fwtool.ACK, b"ok")])
        self.assertEqual(fwtool.Device(t).request(fwtool.HELLO, timeout=0.01), b"ok")
        self.assertEqual(len(t.sent), 3)
        self.assertEqual(t.sent[0], t.sent[2])

    def test_request_is_resent_after_damaged_frame(self):
        t = FakeDevice([(fwtool.NACK, struct.pack("<I", 0x23)), (fwtool.ACK, b"")])
        fwtool.Device(t).request(fwtool.DATA, b"x", timeout=0.01)
        self.assertEqual(len(t.sent), 2)

    def test_nack_raises_with_status_name(self):
        t = FakeDevice([(fwtool.NACK, struct.pack("<I", 0x20))])
        with self.assertRaises(fwtool.UpdateError) as cm:
            fwtool.Device(t).request(fwtool.START, timeout=0.01)
        self.assertEqual(str(cm.exception), "VERSION_REJECTED")
        self.assertEqual(len(t.sent), 1)

    def test_silent_device_times_out(self):
        with self.assertRaises(fwtool.UpdateError) as cm:
            fwtool.Device(FakeDevice([])).request(fwtool.HELLO, timeout=0.01, retries=3)
        self.assertEqual(str(cm.exception), "TIMEOUT")

    def test_boot_without_acknowledgement_is_not_an_error(self):
        # The device may have started the application before its ACK got out.
        self.assertFalse(fwtool.Device(FakeDevice([])).boot(timeout=0.01))
        self.assertTrue(fwtool.Device(FakeDevice([(fwtool.ACK, b"")])).boot(timeout=0.01))

    def test_upload_sends_header_then_chunks_then_end(self):
        image = fwtool.pack_image(bytes(600), (1, 0, 0), 0, KEY)
        acks = [(fwtool.ACK, b""),
                (fwtool.ACK, struct.pack("<I", 252)),
                (fwtool.ACK, struct.pack("<I", 504)),
                (fwtool.ACK, struct.pack("<I", 600)),
                (fwtool.ACK, b"")]
        t = FakeDevice(acks)
        fwtool.Device(t).upload(image, force=True)
        types = [frame[1] for frame in t.sent]
        self.assertEqual(types, [fwtool.START, fwtool.DATA, fwtool.DATA, fwtool.DATA, fwtool.END])
        # START: header, signature, options.
        self.assertEqual(t.sent[0][5:-2], image[:64] + image[-64:] + b"\x01")
        self.assertEqual(t.sent[1][9:-2], image[64:64 + 252])
        self.assertEqual(t.sent[3][5:9], struct.pack("<I", 504))
        self.assertEqual(len(t.sent[3]), 7 + 4 + 96)


class Monitor(unittest.TestCase):
    def test_prints_text_and_hides_protocol_frames(self):
        class Line:
            def __init__(self):
                self.chunks = [b"BOOT status=OK\r\n", fwtool.encode_frame(fwtool.ACK, 1, b"\x00\xff"),
                               b"tick\r\n"]

            def read(self, timeout):
                if not self.chunks:
                    raise KeyboardInterrupt
                return self.chunks.pop(0)

        out = []
        fwtool.monitor(Line(), out.append)
        self.assertEqual("".join(out), "BOOT status=OK\r\ntick\r\n")


class ConstantsMatchFirmware(unittest.TestCase):
    def test_status_codes(self):
        body = re.search(r"typedef enum \{(.*?)\} status_t;", read("core/status.h"), re.S).group(1)
        expected, value = {}, -1
        for name, explicit in re.findall(r"ST_(\w+)(?:\s*=\s*(0x[0-9A-Fa-f]+|\d+))?\s*,", body):
            value = int(explicit, 0) if explicit else value + 1
            expected[value] = name
        self.assertEqual(fwtool.STATUS, expected)

    def test_layout(self):
        text = read("core/layout.h")

        def const(name):
            return int(re.search(r"#define\s+%s\s+(0x[0-9A-Fa-f]+)u" % name, text).group(1), 16)

        self.assertEqual(fwtool.SLOT_BASE, (const("SLOT_A_BASE"), const("SLOT_B_BASE")))
        self.assertEqual(fwtool.SLOT_SIZE, const("SLOT_SIZE"))

    def test_image_layout(self):
        text = read("core/image.h")
        offset = int(re.search(r"#define\s+IMAGE_APP_OFFSET\s+(0x[0-9A-Fa-f]+)u", text).group(1), 16)
        self.assertEqual(fwtool.IMAGE_APP_OFFSET, offset)

        def const(name):
            return int(re.search(r"#define\s+%s\s+(\d+)u" % name, text).group(1))

        self.assertEqual(fwtool.IMAGE_HEADER_SIZE, const("IMAGE_HEADER_SIZE"))
        self.assertEqual(fwtool.IMAGE_HEADER_VER, const("IMAGE_HEADER_VER"))
        self.assertEqual(fwtool.IMAGE_SIG_SIZE, const("IMAGE_SIG_SIZE"))

    def test_protocol_numbers(self):
        text = read("core/proto.h")
        for name in ("HELLO", "START", "DATA", "END", "ABORT", "BOOT", "ACK", "NACK"):
            value = int(re.search(r"PT_%s\s*=\s*(0x[0-9A-Fa-f]+)" % name, text).group(1), 16)
            self.assertEqual(getattr(fwtool, name), value, name)


if __name__ == "__main__":
    unittest.main()
