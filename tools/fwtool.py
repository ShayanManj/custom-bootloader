#!/usr/bin/env python3
"""Firmware packaging and upload tool for the bootloader.

    fwtool.py keygen -o signing-key.pem
    fwtool.py pubkey --key signing-key.pem -o pubkey.c
    fwtool.py pack   --bin app.bin --version 1.1.0 --slot a --key signing-key.pem -o app-a.img
    fwtool.py info   --port tcp:127.0.0.1:5555
    fwtool.py upload --port /dev/tty.usbserial-1 --image-a a.img --image-b b.img --boot
    fwtool.py monitor --port tcp:127.0.0.1:5555

A port is either a serial device path or tcp:HOST:PORT (QEMU).

Images are signed with ECDSA P-256. keygen, pubkey and pack need the
"cryptography" package; talking to a device does not.
"""

import argparse
import hashlib
import os
import socket
import struct
import sys
import time
import zlib

# --- constants shared with the firmware (core/layout.h, image.h, proto.h, status.h)

SLOT_BASE = (0x00010000, 0x00050000)
SLOT_SIZE = 0x00040000
IMAGE_MAGIC = 0x424F4F54
IMAGE_HEADER_SIZE = 64
IMAGE_APP_OFFSET = 0x200       # where the application sits inside a slot
IMAGE_HEADER_VER = 2
IMAGE_SIG_SIZE = 64            # ECDSA P-256 signature: r, s, big-endian

SOF = 0xA5
MAX_PAYLOAD = 256
DATA_CHUNK = MAX_PAYLOAD - 4
HELLO, START, DATA, END, ABORT, BOOT = 1, 2, 3, 4, 5, 6
ACK, NACK = 0x80, 0x81
START_FORCE = 0x01
ENTER_BOOTLOADER = b"U"      # understood by the demo application

STATUS = {
    0x00: "OK", 0x01: "OK_TRIAL", 0x02: "ROLLED_BACK", 0x03: "NO_VALID_IMAGE",
    0x04: "WDT_RESET",
    0x10: "BAD_MAGIC", 0x11: "BAD_HEADER_CRC", 0x12: "BAD_SIZE",
    0x13: "BAD_LOAD_ADDR", 0x14: "BAD_IMAGE_CRC", 0x15: "BAD_VECTORS",
    0x16: "BAD_SIGNATURE", 0x17: "BAD_IMAGE_HASH",
    0x20: "VERSION_REJECTED", 0x21: "BAD_SEQUENCE", 0x22: "BAD_OFFSET",
    0x23: "BAD_FRAME_CRC", 0x24: "TIMEOUT", 0x25: "NOT_STARTED",
    0x30: "FLASH_ERASE_FAILED", 0x31: "FLASH_WRITE_FAILED", 0x32: "META_CORRUPT",
}
SLOT_STATES = ("EMPTY", "NEW", "TRIAL", "CONFIRMED", "BAD")
SLOT_NAMES = ("A", "B")


class UpdateError(Exception):
    """The device rejected a request, or stopped answering."""


# --- image packaging

def parse_version(text):
    parts = text.split(".")
    if len(parts) != 3:
        raise ValueError("version must be MAJOR.MINOR.PATCH")
    major, minor, patch = (int(p) for p in parts)
    if not (0 <= major <= 255 and 0 <= minor <= 255 and 0 <= patch <= 65535):
        raise ValueError("version component out of range")
    return major, minor, patch


def version_word(version):
    major, minor, patch = version
    return (major << 24) | (minor << 16) | patch


def format_version(word):
    return "%d.%d.%d" % (word >> 24, (word >> 16) & 0xFF, word & 0xFFFF)


def pack_image(app, version, slot, key):
    """Returns header + app + signature for an application linked for the
    given slot (0 or 1), signed with a private key from load_private_key()
    or generate_private_key()."""
    if not 8 <= len(app) <= SLOT_SIZE - IMAGE_APP_OFFSET:
        raise ValueError("application size %d does not fit a slot" % len(app))
    head = struct.pack("<IHHIIII32s4s", IMAGE_MAGIC, IMAGE_HEADER_VER, 0,
                       version_word(version), len(app), SLOT_BASE[slot],
                       zlib.crc32(app), hashlib.sha256(app).digest(), b"")
    head += struct.pack("<I", zlib.crc32(head))
    return head + app + sign(key, head)


def image_info(image):
    """Returns (version_word, slot) from an image file's header."""
    if len(image) < IMAGE_HEADER_SIZE + IMAGE_SIG_SIZE:
        raise ValueError("not a firmware image")
    magic, header_ver, _, version, size, load_addr, _ = struct.unpack_from("<IHHIIII", image)
    if magic != IMAGE_MAGIC or load_addr not in SLOT_BASE:
        raise ValueError("not a firmware image")
    if header_ver != IMAGE_HEADER_VER:
        raise ValueError("image format %d is not supported (expected %d); pack it again"
                         % (header_ver, IMAGE_HEADER_VER))
    if size != len(image) - IMAGE_HEADER_SIZE - IMAGE_SIG_SIZE:
        raise ValueError("image file is truncated")
    return version, SLOT_BASE.index(load_addr)


def split_image(image):
    """Returns (header, application, signature) of an image file."""
    return (image[:IMAGE_HEADER_SIZE], image[IMAGE_HEADER_SIZE:-IMAGE_SIG_SIZE],
            image[-IMAGE_SIG_SIZE:])


# --- signing (ECDSA P-256 over SHA-256)

def _crypto():
    try:
        from cryptography.hazmat.primitives import hashes, serialization
        from cryptography.hazmat.primitives.asymmetric import ec, utils
    except ImportError:
        raise UpdateError("signing needs the cryptography package (pip install cryptography)")
    return hashes, serialization, ec, utils


def generate_private_key():
    _, _, ec, _ = _crypto()
    return ec.generate_private_key(ec.SECP256R1())


def private_key_pem(key):
    _, serialization, _, _ = _crypto()
    return key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                             serialization.NoEncryption())


def _check_curve(key):
    _, _, ec, _ = _crypto()
    if not isinstance(key.curve, ec.SECP256R1):
        raise ValueError("the key must be a P-256 (prime256v1) key")
    return key


def load_private_key(path):
    _, serialization, ec, _ = _crypto()
    with open(path, "rb") as f:
        key = serialization.load_pem_private_key(f.read(), password=None)
    if not isinstance(key, ec.EllipticCurvePrivateKey):
        raise ValueError("%s is not an elliptic curve private key" % path)
    return _check_curve(key)


def load_public_key(path):
    """Reads the public key from a PEM file holding either a public key or
    a private key."""
    _, serialization, ec, _ = _crypto()
    with open(path, "rb") as f:
        pem = f.read()
    if b"PRIVATE KEY" in pem:
        return load_private_key(path).public_key()
    key = serialization.load_pem_public_key(pem)
    if not isinstance(key, ec.EllipticCurvePublicKey):
        raise ValueError("%s is not an elliptic curve public key" % path)
    return _check_curve(key)


def sign(key, data):
    """Returns the 64-byte signature of data: r then s, 32 bytes each."""
    hashes, _, ec, utils = _crypto()
    r, s = utils.decode_dss_signature(key.sign(data, ec.ECDSA(hashes.SHA256())))
    return r.to_bytes(32, "big") + s.to_bytes(32, "big")


def public_key_bytes(public_key):
    """The 64 bytes the bootloader is built with: X then Y, 32 bytes each."""
    numbers = public_key.public_numbers()
    return numbers.x.to_bytes(32, "big") + numbers.y.to_bytes(32, "big")


def public_key_c_source(public_key):
    raw = public_key_bytes(public_key)
    rows = [", ".join("0x%02X" % b for b in raw[i:i + 8]) for i in range(0, len(raw), 8)]
    return ("/* Generated by fwtool.py pubkey. The public key that firmware must be\n"
            " * signed for: P-256, X then Y, big-endian. */\n"
            '#include "core/image.h"\n\n'
            "const uint8_t image_pubkey[IMAGE_PUBKEY_SIZE] = {\n    %s,\n};\n"
            % ",\n    ".join(rows))


# --- framing

def crc16(data, crc=0xFFFF):
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else (crc << 1)
            crc &= 0xFFFF
    return crc


def encode_frame(ftype, seq, payload=b""):
    body = struct.pack("<BBH", ftype, seq, len(payload)) + payload
    return bytes([SOF]) + body + struct.pack("<H", crc16(body))


def extract_frame(buf):
    """Removes and returns the first valid response frame in buf (a bytearray)
    as (type, seq, payload), or None if there is no complete one yet. Bytes
    that are not part of a frame (such as log text) are discarded."""
    while True:
        start = buf.find(bytes([SOF]))
        if start < 0:
            del buf[:]
            return None
        del buf[:start]
        if len(buf) < 5:
            return None
        ftype, seq, length = struct.unpack_from("<BBH", buf, 1)
        if ftype not in (ACK, NACK) or length > MAX_PAYLOAD:
            del buf[:1]
            continue
        if len(buf) < 7 + length:
            return None
        (crc,) = struct.unpack_from("<H", buf, 5 + length)
        if crc != crc16(buf[1:5 + length]):
            del buf[:1]
            continue
        payload = bytes(buf[5:5 + length])
        del buf[:7 + length]
        return ftype, seq, payload


# --- transports: anything with read(timeout) -> bytes and write(data)

class TcpTransport:
    def __init__(self, host, port):
        self.sock = socket.create_connection((host, port), timeout=5.0)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def read(self, timeout):
        self.sock.settimeout(max(timeout, 0.001))
        try:
            return self.sock.recv(4096)
        except socket.timeout:
            return b""

    def write(self, data):
        self.sock.sendall(data)

    def close(self):
        self.sock.close()


class SerialTransport:
    def __init__(self, device, baud=115200):
        try:
            import serial
        except ImportError:
            raise UpdateError("serial ports need the pyserial package (pip install pyserial)")
        self.port = serial.Serial(device, baud, timeout=0)

    def read(self, timeout):
        self.port.timeout = timeout
        data = self.port.read(1)
        return data + self.port.read(self.port.in_waiting) if data else b""

    def write(self, data):
        self.port.write(data)

    def close(self):
        self.port.close()


def open_port(spec):
    if spec.startswith("tcp:"):
        _, host, port = spec.split(":")
        return TcpTransport(host, int(port))
    return SerialTransport(spec)


# --- device protocol

class Device:
    def __init__(self, transport):
        self.t = transport
        self.buf = bytearray()
        self.seq = 0

    def _read_reply(self, seq, timeout):
        deadline = time.time() + timeout
        while True:
            frame = extract_frame(self.buf)
            if frame is not None:
                if frame[1] == seq:
                    return frame
                continue                    # reply to an older request
            remaining = deadline - time.time()
            if remaining <= 0:
                return None
            self.buf += self.t.read(remaining)

    def request(self, ftype, payload=b"", timeout=2.0, retries=5):
        """Sends a request and returns the ACK payload. Retries on silence or
        on a frame damaged in transit; raises UpdateError on any other NACK."""
        self.seq = (self.seq + 1) & 0xFF
        frame = encode_frame(ftype, self.seq, payload)
        for _ in range(retries):
            self.t.write(frame)
            reply = self._read_reply(self.seq, timeout)
            if reply is None:
                continue
            rtype, _, rpayload = reply
            if rtype == ACK:
                return rpayload
            (code,) = struct.unpack("<I", rpayload)
            name = STATUS.get(code, "UNKNOWN_%#x" % code)
            if name != "BAD_FRAME_CRC":
                raise UpdateError(name)
        raise UpdateError("TIMEOUT")

    def hello(self, timeout=2.0, retries=5):
        p = self.request(HELLO, timeout=timeout, retries=retries)
        ver_a, ver_b, status = struct.unpack_from("<III", p, 8)
        return {
            "protocol": p[0],
            "bootloader": "%d.%d.%d" % (p[1], p[2], p[3]),
            "states": (SLOT_STATES[p[4]], SLOT_STATES[p[5]]),
            "target": p[6],
            "active": p[7],
            "versions": (ver_a, ver_b),
            "last_boot_status": STATUS.get(status, "UNKNOWN"),
        }

    def enter_bootloader(self, timeout=8.0):
        """Gets the bootloader's attention: it listens briefly after every
        reset, and a running application resets into it on request."""
        deadline = time.time() + timeout
        asked = False
        while time.time() < deadline:
            try:
                return self.hello(timeout=0.05, retries=1)
            except UpdateError as e:
                if str(e) != "TIMEOUT":
                    raise
            if not asked and time.time() > deadline - timeout + 0.5:
                self.t.write(ENTER_BOOTLOADER)
                asked = True
        raise UpdateError("TIMEOUT")

    def upload(self, image, force=False, progress=None):
        header, body, signature = split_image(image)
        options = START_FORCE if force else 0
        # The signature goes first so that the device can refuse an image
        # it will not accept before it erases anything.
        self.request(START, header + signature + bytes([options]), timeout=10.0, retries=2)
        offset = 0
        while offset < len(body):
            chunk = body[offset:offset + DATA_CHUNK]
            reply = self.request(DATA, struct.pack("<I", offset) + chunk)
            (offset,) = struct.unpack("<I", reply)
            if progress:
                progress(offset, len(body))
        self.request(END, timeout=10.0, retries=2)

    def abort(self):
        self.request(ABORT)

    def boot(self, timeout=2.0):
        """Asks the device to leave update mode. Returns False if it did not
        acknowledge: it may have started the application before the reply
        got out, so silence here is not treated as a failure."""
        try:
            self.request(BOOT, timeout=timeout)
        except UpdateError as e:
            if str(e) != "TIMEOUT":
                raise
            return False
        return True


def monitor(transport, write):
    """Passes the device's text output to write() until interrupted.
    Protocol frames mixed into the stream are left out."""
    buf = bytearray()
    try:
        while True:
            buf += transport.read(0.2)
            while extract_frame_or_text(buf, write):
                pass
    except KeyboardInterrupt:
        pass


def extract_frame_or_text(buf, write):
    """Writes out text up to the next frame start and drops one complete
    frame. Returns False when it needs more data."""
    start = buf.find(bytes([SOF]))
    end = len(buf) if start < 0 else start
    if end:
        write(buf[:end].decode("ascii", "replace"))
        del buf[:end]
    if start < 0 or len(buf) < 5:
        return False
    (length,) = struct.unpack_from("<H", buf, 3)
    if buf[1] not in (ACK, NACK) or length > MAX_PAYLOAD:
        del buf[:1]
        return True
    if len(buf) < 7 + length:
        return False
    del buf[:7 + length]
    return True


# --- command line

def cmd_keygen(args):
    # Opened so that an existing key is never overwritten, and readable by
    # the owner only.
    try:
        fd = os.open(args.output, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    except FileExistsError:
        raise ValueError("%s already exists; not overwriting a key" % args.output)
    with os.fdopen(fd, "wb") as f:
        f.write(private_key_pem(generate_private_key()))
    print("%s: new P-256 signing key. Keep it private; the bootloader only needs "
          "its public half." % args.output)


def cmd_pubkey(args):
    source = public_key_c_source(load_public_key(args.key))
    with open(args.output, "w") as f:
        f.write(source)


def cmd_pack(args):
    with open(args.bin, "rb") as f:
        app = f.read()
    image = pack_image(app, parse_version(args.version), SLOT_NAMES.index(args.slot.upper()),
                       load_private_key(args.key))
    with open(args.output, "wb") as f:
        f.write(image)
    print("%s: version %s, slot %s, %d bytes" % (args.output, args.version, args.slot.upper(), len(image)))


def print_info(info):
    print("bootloader %s, protocol %d" % (info["bootloader"], info["protocol"]))
    for i in range(2):
        version = format_version(info["versions"][i]) if info["versions"][i] else "-"
        marks = " (active)" if i == info["active"] and info["states"][i] != "EMPTY" else ""
        print("slot %s: %-9s version %s%s" % (SLOT_NAMES[i], info["states"][i], version, marks))
    print("next update goes to slot %s" % SLOT_NAMES[info["target"]])
    print("last boot status: %s" % info["last_boot_status"])


def cmd_info(args):
    dev = Device(open_port(args.port))
    print_info(dev.enter_bootloader())
    if args.boot:
        dev.boot()


def cmd_monitor(args):
    def write(text):
        sys.stdout.write(text)
        sys.stdout.flush()

    monitor(open_port(args.port), write)


def cmd_upload(args):
    images = {}
    for path in (args.image_a, args.image_b):
        if path:
            with open(path, "rb") as f:
                data = f.read()
            images[image_info(data)[1]] = data
    dev = Device(open_port(args.port))
    info = dev.enter_bootloader()
    target = info["target"]
    if target not in images:
        raise UpdateError("device wants an image for slot %s; pass --image-%s"
                          % (SLOT_NAMES[target], SLOT_NAMES[target].lower()))
    image = images[target]
    print("uploading version %s to slot %s"
          % (format_version(image_info(image)[0]), SLOT_NAMES[target]))

    def progress(done, total):
        sys.stdout.write("\r%d / %d bytes" % (done, total))
        sys.stdout.flush()

    dev.upload(image, force=args.force, progress=progress)
    print("\nupload complete")
    if args.boot:
        if dev.boot():
            print("device is booting the new image")
        else:
            print("no reply to the boot request; the device may already be booting")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)

    p = sub.add_parser("keygen", help="create a signing key")
    p.add_argument("-o", "--output", required=True, help="private key file to create (PEM)")
    p.set_defaults(func=cmd_keygen)

    p = sub.add_parser("pubkey", help="write a key's public half as C source for the bootloader")
    p.add_argument("--key", required=True, help="private or public key (PEM)")
    p.add_argument("-o", "--output", required=True)
    p.set_defaults(func=cmd_pubkey)

    p = sub.add_parser("pack", help="make a signed image from an application binary")
    p.add_argument("--bin", required=True)
    p.add_argument("--version", required=True)
    p.add_argument("--slot", required=True, choices=["a", "b", "A", "B"])
    p.add_argument("--key", required=True, help="private signing key (PEM)")
    p.add_argument("-o", "--output", required=True)
    p.set_defaults(func=cmd_pack)

    p = sub.add_parser("info", help="show the device's slots and boot status")
    p.add_argument("--port", required=True)
    p.add_argument("--boot", action="store_true", help="leave the bootloader afterwards")
    p.set_defaults(func=cmd_info)

    p = sub.add_parser("upload", help="upload a firmware image")
    p.add_argument("--port", required=True)
    p.add_argument("--image-a", help="image linked for slot A")
    p.add_argument("--image-b", help="image linked for slot B")
    p.add_argument("--force", action="store_true", help="allow the same or an older version")
    p.add_argument("--boot", action="store_true", help="boot the new image afterwards")
    p.set_defaults(func=cmd_upload)

    p = sub.add_parser("monitor", help="print the device's UART output (Ctrl-C to stop)")
    p.add_argument("--port", required=True)
    p.set_defaults(func=cmd_monitor)

    args = parser.parse_args(argv)
    try:
        args.func(args)
    except (UpdateError, ValueError, OSError) as e:
        print("error: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
