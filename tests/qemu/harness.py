"""Runs firmware in QEMU and exposes its UART as a byte stream."""

import os
import socket
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUILD = os.path.join(ROOT, "build")
sys.path.insert(0, os.path.join(ROOT, "tools"))


def image(name):
    """Contents of a firmware image built by `make all`, e.g. good-1.0.0-a."""
    with open(os.path.join(BUILD, "app-%s.img" % name), "rb") as f:
        return f.read()


def binary(name):
    """The application inside that image, before packing."""
    with open(os.path.join(BUILD, "app-%s.bin" % name), "rb") as f:
        return f.read()


def start_request(img, options=0):
    """Payload of a START request for an image: header, signature, options."""
    from fwtool import split_image
    header, _, signature = split_image(img)
    return header + signature + bytes([options])


def provision(q, name="good-1.0.0-a"):
    """Installs a first image on a blank device and waits until it runs
    confirmed. Returns the protocol Device."""
    from fwtool import Device
    q.read_until(b"status=NO_VALID_IMAGE", timeout=3.0)
    dev = Device(q)
    dev.hello()
    dev.upload(image(name))
    dev.boot()
    q.read_until(b"state=CONFIRMED", timeout=5.0)
    q.read_until(b"tick", timeout=3.0)
    return dev


def _free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Qemu:
    """A QEMU mps2-an385 instance with UART0 connected to a TCP socket.

    QEMU waits for the socket connection before starting the CPU, so no
    output from the first boot is lost.
    """

    def __init__(self, kernel=None):
        self.port = _free_port()
        self.log = b""      # everything received so far
        self.pos = 0        # how far read_until has consumed the log
        self.proc = subprocess.Popen(
            [
                "qemu-system-arm", "-M", "mps2-an385", "-nographic",
                "-monitor", "none",
                "-serial", "tcp:127.0.0.1:%d,server=on,wait=on" % self.port,
                "-kernel", kernel or os.path.join(BUILD, "boot.elf"),
            ],
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
        )
        self.sock = self._connect()

    def _connect(self):
        deadline = time.time() + 5.0
        while True:
            try:
                s = socket.create_connection(("127.0.0.1", self.port), timeout=1.0)
                s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                return s
            except OSError:
                if self.proc.poll() is not None:
                    raise RuntimeError("QEMU exited: %s" % self.proc.stderr.read().decode())
                if time.time() > deadline:
                    self.proc.kill()
                    raise
                time.sleep(0.05)

    def read(self, timeout):
        """Returns whatever arrives within timeout seconds (possibly b'')."""
        self.sock.settimeout(max(timeout, 0.001))
        try:
            data = self.sock.recv(4096)
        except socket.timeout:
            return b""
        self.log += data
        return data

    def write(self, data):
        self.sock.sendall(data)

    def read_until(self, token, timeout=5.0):
        """Waits for token in the output not yet consumed by an earlier
        read_until; returns the output up to and including it. Output read
        through read() by someone else (the protocol layer) is seen too."""
        deadline = time.time() + timeout
        while True:
            at = self.log.find(token, self.pos)
            if at >= 0:
                chunk = self.log[self.pos:at + len(token)]
                self.pos = at + len(token)
                return chunk
            remaining = deadline - time.time()
            if remaining <= 0:
                raise TimeoutError("did not see %r; got %r" % (token, self.log[self.pos:]))
            self.read(remaining)

    def read_available(self, duration):
        """Collects all output for a fixed duration."""
        buf = b""
        deadline = time.time() + duration
        while time.time() < deadline:
            buf += self.read(deadline - time.time())
        return buf

    def close(self):
        try:
            self.sock.close()
        finally:
            self.proc.kill()
            self.proc.wait()
            self.proc.stderr.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()
