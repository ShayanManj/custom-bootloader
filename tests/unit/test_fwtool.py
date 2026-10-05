"""Host tool tests that need no device, including checks that its constants
agree with the firmware headers."""

import os
import re
import struct
import sys
import unittest
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import fwtool  # noqa: E402


def read(path):
    with open(os.path.join(ROOT, path)) as f:
        return f.read()


class Packaging(unittest.TestCase):
    def test_header_fields(self):
        app = bytes(range(200))
        image = fwtool.pack_image(app, (1, 2, 3), 1)
        self.assertEqual(len(image), 64 + len(app))
        magic, hver, flags, version, size, load, crc = struct.unpack_from("<IHHIIII", image)
        self.assertEqual(magic, 0x424F4F54)
        self.assertEqual((hver, flags), (1, 0))
        self.assertEqual(version, 0x01020003)
        self.assertEqual(size, 200)
        self.assertEqual(load, 0x00050000)
        self.assertEqual(crc, zlib.crc32(app))
        self.assertEqual(struct.unpack_from("<I", image, 60)[0], zlib.crc32(image[:60]))
        self.assertEqual(image[64:], app)

    def test_image_info_reads_back_version_and_slot(self):
        image = fwtool.pack_image(b"\0" * 16, (2, 0, 1), 0)
        self.assertEqual(fwtool.image_info(image), (0x02000001, 0))
        with self.assertRaises(ValueError):
            fwtool.image_info(image[:-1])
        with self.assertRaises(ValueError):
            fwtool.image_info(b"not an image" * 10)

    def test_rejects_application_that_does_not_fit(self):
        with self.assertRaises(ValueError):
            fwtool.pack_image(b"", (1, 0, 0), 0)
        with self.assertRaises(ValueError):
            fwtool.pack_image(b"\0" * (0x40000 - 511), (1, 0, 0), 0)

    def test_version_parsing(self):
        self.assertEqual(fwtool.parse_version("1.10.300"), (1, 10, 300))
        self.assertEqual(fwtool.format_version(0x010A012C), "1.10.300")
        for bad in ("1.0", "1.0.0.0", "256.0.0", "a.b.c"):
            with self.assertRaises(ValueError):
                fwtool.parse_version(bad)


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
        image = fwtool.pack_image(bytes(600), (1, 0, 0), 0)
        acks = [(fwtool.ACK, b""),
                (fwtool.ACK, struct.pack("<I", 252)),
                (fwtool.ACK, struct.pack("<I", 504)),
                (fwtool.ACK, struct.pack("<I", 600)),
                (fwtool.ACK, b"")]
        t = FakeDevice(acks)
        fwtool.Device(t).upload(image, force=True)
        types = [frame[1] for frame in t.sent]
        self.assertEqual(types, [fwtool.START, fwtool.DATA, fwtool.DATA, fwtool.DATA, fwtool.END])
        self.assertEqual(t.sent[0][5:5 + 65], image[:64] + b"\x01")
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

    def test_protocol_numbers(self):
        text = read("core/proto.h")
        for name in ("HELLO", "START", "DATA", "END", "ABORT", "BOOT", "ACK", "NACK"):
            value = int(re.search(r"PT_%s\s*=\s*(0x[0-9A-Fa-f]+)" % name, text).group(1), 16)
            self.assertEqual(getattr(fwtool, name), value, name)


if __name__ == "__main__":
    unittest.main()
