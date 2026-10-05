# Host tool, protocol and status codes

## fwtool.py

A port is a serial device path, or `tcp:HOST:PORT` for QEMU. Serial ports
need the `pyserial` package; TCP needs nothing beyond Python 3.9.

| Command | Purpose |
|---|---|
| `pack --bin APP.bin --version M.m.p --slot a\|b -o OUT.img` | Add an image header to a raw application binary linked for that slot |
| `info --port PORT [--boot]` | Show slot states, versions, the slot the next update goes to, and the last boot status |
| `upload --port PORT --image-a A.img --image-b B.img [--force] [--boot]` | Upload the image that matches the device's target slot. `--force` allows the same or an older version. `--boot` starts it afterwards |
| `monitor --port PORT` | Print the device's UART text output until Ctrl-C |

`info` and `upload` first get the bootloader's attention. The bootloader
listens for 300 ms after every reset; if an application is running instead,
the tool sends it the byte `U`, which the demo application answers by
resetting into update mode. Without `--boot` the device stays in update mode
and boots by itself after 10 s of silence. The exception is a device with no
bootable image when the host connected (recovery mode): it stays in update
mode until it is told to boot, so use `--boot` for a first install.

The tool exits with status 0 on success and 1 on failure, printing the
status name the device returned (for example `error: VERSION_REJECTED`).

## Image file

64-byte little-endian header followed by the application binary.

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | Magic `0x424F4F54` |
| 4 | 2 | Header version (1) |
| 6 | 2 | Flags (0) |
| 8 | 4 | Version: `major << 24 \| minor << 16 \| patch` |
| 12 | 4 | Application size in bytes |
| 16 | 4 | Base address of the slot the application is linked for |
| 20 | 4 | CRC-32 of the application |
| 24 | 36 | Reserved (0) |
| 60 | 4 | CRC-32 of bytes 0 to 59 |

In flash the header is at the slot base and the application at slot base +
`0x200`.

## UART protocol

115200 baud, 8N1. The host sends a request and the device answers each one
with exactly one ACK or NACK carrying the same sequence number.

```
SOF 0xA5 | type | seq | len (2, LE) | payload (len, max 256) | CRC-16 (2, LE)
```

The CRC is CRC-16/CCITT-FALSE over type, seq, len and payload.

| Type | Name | Request payload | ACK payload |
|---|---|---|---|
| `0x01` | HELLO | none | 20 bytes, see below |
| `0x02` | START | image header (64) + options (1, bit 0 = force) | none; the target slot has been erased |
| `0x03` | DATA | offset (4) + 1 to 252 data bytes | next expected offset (4) |
| `0x04` | END | none | none; the image is validated and marked NEW |
| `0x05` | ABORT | none | none |
| `0x06` | BOOT | none | none; the device leaves update mode |
| `0x80` | ACK | | |
| `0x81` | NACK | | status code (4) |

HELLO reply: protocol version (1), bootloader version major, minor, patch
(3), state of slot A and B (2), target slot for the next update (1), active
slot (1), version in slot A (4), version in slot B (4), last boot status (4).
Slot states: 0 EMPTY, 1 NEW, 2 TRIAL, 3 CONFIRMED, 4 BAD.

Rules worth knowing when writing another host:

- DATA must arrive in order. The previous DATA frame sent again is
  acknowledged again without being rewritten, so a host can safely resend
  after a lost ACK.
- The image header is written to flash last, after the body has been
  verified, so an interrupted transfer never leaves a slot that looks valid.
- A frame with a bad CRC is answered with NACK `BAD_FRAME_CRC`; resend it.
- Send each frame in one burst. A pause of 50 ms inside a frame makes the
  device drop what it has received of it.
- END sent again after a successful END is acknowledged again. If BOOT gets
  no reply, the device has most likely already left update mode.

## Status codes

Used in the boot log (`BOOT status=...`), in the HELLO reply, and as NACK
reasons.

| Code | Name | Meaning |
|---|---|---|
| `0x00` | `OK` | Booted a confirmed image |
| `0x01` | `OK_TRIAL` | Booted a new image that has not confirmed itself yet |
| `0x02` | `ROLLED_BACK` | A trial image ran out of attempts; booted the previous image |
| `0x03` | `NO_VALID_IMAGE` | Nothing bootable; waiting in recovery mode |
| `0x04` | `WDT_RESET` | Booted a confirmed image after the watchdog reset it |
| `0x10` | `BAD_MAGIC` | No image header, or an unknown header version |
| `0x11` | `BAD_HEADER_CRC` | Header corrupted |
| `0x12` | `BAD_SIZE` | Size does not fit the slot, or a request had the wrong length |
| `0x13` | `BAD_LOAD_ADDR` | Image was linked for the other slot |
| `0x14` | `BAD_IMAGE_CRC` | Application bytes do not match the header's CRC |
| `0x15` | `BAD_VECTORS` | Stack pointer or reset vector points outside RAM or the image |
| `0x20` | `VERSION_REJECTED` | Not newer than the confirmed image, and not forced |
| `0x21` | `BAD_SEQUENCE` | Unknown request type |
| `0x22` | `BAD_OFFSET` | DATA frame out of order |
| `0x23` | `BAD_FRAME_CRC` | Frame damaged in transit |
| `0x24` | `TIMEOUT` | Reported by the host tool when the device does not answer |
| `0x25` | `NOT_STARTED` | DATA or END without a successful START |
| `0x30` | `FLASH_ERASE_FAILED` | |
| `0x31` | `FLASH_WRITE_FAILED` | |
| `0x32` | `META_CORRUPT` | Reserved |

## Boot log line

```
BOOT status=OK_TRIAL slot=B ver=1.1.0 attempts=2 reset=SOFT
```

`attempts` is the number of trial boots left for an unconfirmed image.
`reset` is the cause of the reset that led to this boot: `POR` (power-on),
`SOFT` (requested by software), or `WDT` (watchdog).
