# Custom Bootloader and Firmware Update System — Design

Date: 2026-10-04
Author: Shayan Amjad

Revised 2026-12-29: firmware signing added (image format version 2,
protocol version 2). See section 15.

## 1. Purpose

A small bootloader for an ARM Cortex-M target, written in bare-metal C, that
validates and starts application firmware, accepts firmware updates over UART,
and recovers automatically from failed updates.

The project demonstrates understanding of what happens before an application
starts: reset handling, memory layout, flash programming, image validation,
watchdog use, and fail-safe update logic.

### Success criteria

- The bootloader boots a valid application from one of two slots.
- A new image can be uploaded over UART with a host tool and is booted on the
  next reset.
- A corrupted, truncated, or older image is rejected with a specific error code.
- An image that is not signed with the device's key, or was changed after
  signing, is rejected before anything is erased.
- An image that boots but never confirms itself is rolled back automatically.
- A power cut at any point of an update or metadata write leaves the device
  bootable.
- All of the above is covered by automated tests that run without hardware.

### Out of scope

- Image encryption, and the hardware side of secure boot: debug port
  lockdown, a write-protected bootloader, key storage in hardware (section 15).
- Delta or compressed updates.
- Update transports other than UART.

## 2. Target and toolchain

| Item | Choice |
|---|---|
| Development target | QEMU `mps2-an385` machine (Cortex-M3) |
| Future target | STM32 board, added as a second HAL backend |
| Compiler | `arm-none-eabi-gcc`, C11, `-ffreestanding`, no vendor HAL, no libc dependency in the bootloader |
| Build | GNU Make |
| Host tool and integration tests | Python 3 |
| Unit tests | Native host build of the portable core, plain C test runner |

`mps2-an385` is used because its code memory region is writable and it emulates
a UART (CMSDK UART) and a watchdog (CMSDK APB watchdog). QEMU's STM32 machines
model flash as read-only and have no flash controller, so in-system
programming cannot be exercised on them.

The first implementation step verifies three assumptions on QEMU: the code
region is writable by the guest, its contents survive a guest reset, and the
watchdog resets the machine. If any fails, the design is revisited before
further work.

## 3. Architecture

```
+-------------------------------------------------------------+
|  boot/main.c            boot flow, recovery loop            |
+-------------------------------------------------------------+
|  core/ (portable, no hardware access)                       |
|    crc.c   image.c   meta.c   slot.c   proto.c   update.c   |
+-------------------------------------------------------------+
|  hal/hal.h              flash, uart, watchdog, reset, time  |
+----------------------+--------------------+-----------------+
|  hal/mps2 (QEMU)     |  hal/host (tests)  |  hal/stm32 (later)
+----------------------+--------------------+-----------------+
```

The `core` modules contain all decision logic and never touch registers. They
compile both for the target and natively for unit tests. Each HAL backend
implements the same header.

### 3.1 HAL interface

```c
int      hal_flash_erase(uint32_t addr, uint32_t len);   /* sector aligned */
int      hal_flash_write(uint32_t addr, const void *src, uint32_t len);
void     hal_flash_read(uint32_t addr, void *dst, uint32_t len);
void     hal_uart_init(void);
void     hal_uart_putc(uint8_t c);
int      hal_uart_getc(uint8_t *c, uint32_t timeout_ms); /* 0 ok, <0 timeout */
void     hal_wdt_start(uint32_t timeout_ms);
void     hal_wdt_feed(void);
uint32_t hal_reset_cause(void);                          /* HAL_RESET_* */
void     hal_system_reset(void);
uint32_t hal_time_ms(void);
```

Flash rules enforced by every backend, including the QEMU one where the
underlying memory is plain RAM:

- Sector size is 4 KB; erase works on whole sectors and sets all bytes to `0xFF`.
- A write can only clear bits (1 to 0). Writing to a non-erased location returns
  an error.

The watchdog reset cause on `mps2-an385` is not latched by hardware, so the
QEMU backend records it in a small no-init RAM region that survives a guest
reset. A real STM32 backend reads `RCC_CSR` instead.

## 4. Memory layout

| Region | Start | Size | Notes |
|---|---|---|---|
| Bootloader | `0x00000000` | 32 KB | Never rewritten in the field |
| Metadata copy 0 | `0x00008000` | 4 KB | One sector |
| Metadata copy 1 | `0x00009000` | 4 KB | One sector |
| Reserved | `0x0000A000` | 24 KB | |
| Slot A | `0x00010000` | 256 KB | Header at +0, signature at +0x40, application at +0x200 |
| Slot B | `0x00050000` | 256 KB | Header at +0, signature at +0x40, application at +0x200 |
| RAM | `0x20000000` | 4 MB | Top 256 bytes reserved as no-init shared area |

The layout lives in one header (`core/layout.h`) shared by the bootloader, the
application linker scripts, and the host tool.

## 5. Image format

An image file is a 64-byte header, the application binary, and a 64-byte
signature. In a slot, the header is stored at the slot base, the signature
directly after it, and the application at `slot_base + 0x200`; the remaining
bytes in between are unused.

The application starts with its vector table, and Cortex-M ignores the low
bits of the vector table address (`VTOR`), so the table must start on a
boundary at least as large as the table itself. An offset of 512 bytes covers
vector tables of up to 128 entries.

| Offset | Size | Field | Description |
|---|---|---|---|
| 0 | 4 | `magic` | `0x424F4F54` ("BOOT") |
| 4 | 2 | `header_version` | Currently 2 |
| 6 | 2 | `flags` | Reserved, 0 |
| 8 | 4 | `version` | Firmware version, `major<<24 | minor<<16 | patch` |
| 12 | 4 | `size` | Application size in bytes, header excluded |
| 16 | 4 | `load_addr` | Slot base address this image was linked for |
| 20 | 4 | `image_crc` | CRC32 of the application bytes |
| 24 | 32 | `image_hash` | SHA-256 of the application bytes |
| 56 | 4 | `reserved` | 0 |
| 60 | 4 | `header_crc` | CRC32 of bytes 0..59 |

All fields are little-endian. CRC32 is the IEEE 802.3 polynomial (same as zlib),
so the host tool and the target agree without custom code on the host.

The signature is ECDSA P-256 over the SHA-256 of the 64 header bytes, stored
as `r` then `s`, big-endian. Section 15 explains why the header is what gets
signed.

An image is valid when, in this order: magic and header version match, header
CRC matches, `size` is at least 8 and fits the slot after the 0x200 offset,
`load_addr` equals the base of the slot it sits in, the signature verifies
against the bootloader's public key, the image CRC matches, the image SHA-256
matches, and the initial stack pointer and reset vector in the vector table
point into RAM and into the slot respectively.

Because code executes in place, an image is linked for one specific slot. The
build produces both an A and a B image of each application version, and the
host tool sends the one matching the slot the bootloader asks for.

## 6. Boot metadata

One record, stored twice (one sector each):

| Field | Description |
|---|---|
| `magic` | Identifies a metadata record |
| `seq` | Incremented on every write; the valid copy with the higher value wins |
| `slot_state[2]` | `EMPTY`, `NEW`, `TRIAL`, `CONFIRMED`, `BAD` |
| `trial_attempts_left` | Boots remaining for a `TRIAL` slot (starts at 3) |
| `active_slot` | Slot chosen on the last successful boot decision |
| `last_boot_status` | Status code from the previous boot (section 9) |
| `crc` | CRC32 of the record |

Write procedure: erase and write the copy that is *not* currently the newest
valid one. A power cut during the write leaves the other copy intact. If both
copies are invalid (first boot, blank flash), the bootloader rebuilds the
metadata by validating both slots directly.

## 7. Boot flow

1. Initialise clocks as needed, UART, and time base.
2. Read the reset cause and the metadata.
3. Process any request left by the application in the shared RAM area: a
   confirm request marks the running `TRIAL` slot `CONFIRMED`; a "stay in
   bootloader" request enters update mode directly. The area is then cleared.
4. Listen on UART for an update request for 300 ms. If a valid HELLO frame
   arrives, enter update mode (section 8).
5. Select the slot to boot:
   - Candidates are slots in state `CONFIRMED`, `NEW`, or `TRIAL` that pass
     full image validation. A slot that fails validation is marked `BAD`.
   - Prefer a `NEW` or `TRIAL` slot (a pending update); otherwise the
     `CONFIRMED` active slot (the one booted last); otherwise the `CONFIRMED`
     slot with the highest version. Preferring the active slot keeps a forced
     downgrade in place when the other slot still holds a newer image.
6. If the selected slot is `NEW`, mark it `TRIAL` with 3 attempts. If it is
   `TRIAL`, decrement the attempts; when none are left, mark it `BAD` and go
   back to step 5.
7. Record the boot status, start the watchdog (2 s timeout), set `VTOR` to the
   application vector table, load the stack pointer, and jump to the reset
   vector.
8. If no slot is bootable, enter recovery mode: stay in update mode
   indefinitely, feeding the watchdog, reporting the status code on UART.

### Application responsibilities

- Feed the watchdog periodically.
- After its own self-check passes, confirm the image. Confirmation is requested
  through the shared no-init RAM area (a magic value plus slot number) followed
  by a system reset; the bootloader sees the request on the next boot, marks the
  slot `CONFIRMED`, and boots it again. Only the bootloader ever writes
  metadata, so the application carries no flash driver.
- The same shared area carries a "stay in bootloader" request so the
  application can hand over to update mode on command.

### Rollback

An image that hangs or crashes before confirming is reset by the watchdog.
After three failed attempts its slot is marked `BAD` and the previous
`CONFIRMED` slot is booted. The update always targets the slot that is not
currently confirmed and running, so the working image is never erased.

## 8. UART update protocol

115200 baud, 8N1. The host is the master; every frame is answered.

Frame:

| Field | Size | Description |
|---|---|---|
| SOF | 1 | `0xA5` |
| type | 1 | Command or response type |
| seq | 1 | Sequence number, echoed in the response |
| len | 2 | Payload length, little-endian, max 256 |
| payload | `len` | |
| crc16 | 2 | CRC-16/CCITT-FALSE over type..payload |

Commands:

| Type | Payload | Response |
|---|---|---|
| `HELLO` | none | Protocol version, bootloader version, slot states and versions, target slot for the next update, last boot status |
| `START` | 64-byte image header + 64-byte signature + 1 byte options (bit 0 = force) | ACK after the target slot is erased, or NACK with reason |
| `DATA` | offset (4) + bytes | ACK with next expected offset, or NACK |
| `END` | none | ACK after full image validation and metadata update, or NACK |
| `ABORT` | none | ACK; target slot marked `EMPTY` |
| `BOOT` | none | ACK, then leave update mode and continue the boot flow |

Rules:

- `START` is rejected if the header is invalid, the image does not fit, the
  `load_addr` is not the target slot, the signature does not verify, or the
  version is not higher than the confirmed image (unless the force option is
  set by the host tool with `--force`). The checks run in that order and all
  of them come before the erase.
- `DATA` must arrive in order; a repeated frame with the previous offset is
  acknowledged again without rewriting (retransmission after a lost ACK).
- The slot becomes `NEW` only after `END` validates the complete image in
  flash. An interrupted transfer leaves the slot `EMPTY` and the device boots
  the existing image.
- The bootloader feeds the watchdog while in update mode and drops back to the
  boot flow after 10 s without a valid frame (except in recovery mode).

## 9. Boot status and error codes

A single enumeration is used for the boot status in metadata, UART log lines,
and protocol NACK reasons. Groups:

- Boot: `OK`, `OK_TRIAL`, `ROLLED_BACK`, `NO_VALID_IMAGE`, `WDT_RESET`
- Image: `BAD_MAGIC`, `BAD_HEADER_CRC`, `BAD_SIZE`, `BAD_LOAD_ADDR`,
  `BAD_IMAGE_CRC`, `BAD_VECTORS`, `BAD_SIGNATURE`, `BAD_IMAGE_HASH`
- Update: `VERSION_REJECTED`, `BAD_SEQUENCE`, `BAD_OFFSET`, `BAD_FRAME_CRC`,
  `TIMEOUT`, `NOT_STARTED`
- Flash: `FLASH_ERASE_FAILED`, `FLASH_WRITE_FAILED`, `META_CORRUPT`

The bootloader prints one line per boot, for example
`BOOT status=OK_TRIAL slot=B ver=1.1.0 attempts=2 reset=WDT`.

## 10. Host tool

`tools/fwtool.py`:

- `keygen` — creates a P-256 signing key.
- `pubkey` — writes a key's public half as the C array the bootloader is
  built with.
- `pack` — takes a raw application binary, version, slot, and signing key;
  writes a signed image file.
- `info` — sends `HELLO` and prints the device state.
- `upload` — queries the target slot, selects the matching image file, and
  performs the transfer with retries. `--force` permits a downgrade.

It connects to a serial device or to a TCP socket (QEMU's serial port).

## 11. Demo applications

`app/` builds a minimal application, per slot and per version, that prints its
version and slot, confirms itself, and feeds the watchdog in a loop. Build
variants for testing:

- `good` — behaves correctly.
- `noconfirm` — never confirms and stops feeding the watchdog (rollback test).

## 12. Testing

### Unit tests (host)

The `core` modules are built natively against `hal/host`, an in-RAM flash that
enforces the flash rules and can inject a failure after N write operations.

- CRC32 and CRC16 against known vectors; SHA-256 against the FIPS 180-4
  vectors and the padding edge lengths.
- Image validation: one test per rejection reason.
- Signatures: wrong key, damaged and missing signature, header or
  application changed after signing with the checksums repaired, an
  application that does not match the signed hash.
- Metadata: selection of the newest copy, recovery from one corrupt copy,
  rebuild from blank, and a power cut injected at every write step.
- Slot selection: every combination of slot states and versions.
- Protocol: frame parsing with corruption, out-of-order and repeated `DATA`,
  full transfer, abort, version rejection.

### Integration tests (QEMU)

Python scripts start QEMU, talk to the UART, and assert on the boot log:

1. First boot with a factory image in slot A.
2. Upload a newer image; it boots as trial, confirms, and becomes active.
3. Upload a corrupted image; rejected; old image still boots.
4. Transfer interrupted mid-way; old image still boots.
5. Downgrade rejected; accepted with `--force`.
6. Upload the `noconfirm` image; three watchdog resets, then rollback.
7. Both slots invalid; device stays in recovery and accepts an upload.
8. Image signed with another key; rejected with nothing erased, including
   when both slots hold good images and in recovery mode.
9. Damaged signature; patched application with repaired checksums; old
   image relabelled with a higher version. All rejected.

## 13. Repository layout

```
boot/        bootloader entry, startup code, linker script
core/        portable logic (crc, sha256, image, meta, slot, proto, update, layout.h)
hal/         hal.h, mps2/, host/
app/         demo application, startup code, linker script template
tools/       fwtool.py
third_party/ micro-ecc (git submodule)
tests/unit/  host unit tests
tests/qemu/  integration tests
docs/        design and usage documentation
Makefile
README.md
```

## 14. Porting to STM32 (later)

Adding a real board means writing `hal/stm32/` (flash unlock/erase/program via
the FLASH registers, USART, IWDG, `RCC_CSR` reset cause), a startup file, and
adjusting `layout.h` to the device's flash sector map. No `core` code changes.

## 15. Firmware signing and threat model

### Mechanism

The host tool signs each image with an ECDSA P-256 private key. The
bootloader is built with the matching public key and nothing else; no secret
is stored on the device. Verification uses micro-ecc (release 2.1, as a git
submodule, built with only the P-256 curve) and a SHA-256 implementation in
`core/sha256.c`.

The header carries the SHA-256 of the application, and the signature is over
the header. Two things follow from signing the header and not the whole
file:

- The signature can be checked from the `START` request alone. A request
  from a host without the key is refused before the target slot is erased,
  so it cannot cost the device its fallback image.
- The version and the slot address are signed along with the application. A
  genuine old image cannot be given a higher version number to get past the
  downgrade check, and an image cannot be moved to the slot it was not
  linked for.

The signature is checked again at `END`, together with the application's
hash, and on every boot before an image is started. The CRC-32 fields stay:
they report accidental damage under their own status codes, and a CRC is
easy to match on purpose, so they carry no security weight.

The build takes its key from `SIGN_KEY`. By default this is a development
key that `make` generates on first use and git ignores, which is enough for
the tests and for QEMU. A product would keep the private key off developer
machines and build the bootloader from the public key alone.

### What this protects against

The attacker considered here can reach the UART, can read every image ever
released, and does not have the private key.

- Installing firmware from any other source through the update protocol,
  including in recovery mode on a blank device.
- Installing a released image that has been modified, whatever is done to
  its checksums afterwards.
- Passing an old release off as a newer one, or installing an image in the
  wrong slot.
- Making the device erase its fallback slot with a made-up request.
- Starting an image whose flash contents changed after installation; the
  check on every boot catches this as long as the bootloader itself is
  intact.

### What it does not protect against

- **Physical access with a debug probe.** Whoever can write flash directly
  can replace the bootloader or just its public key. Closing this needs the
  chip's readout and write protection (RDP and WRP on an STM32) and a
  bootloader region that cannot be rewritten. None of that exists on the
  QEMU target, and the bootloader does not verify itself.
- **Loss of the private key.** There is one key, no second key to fall back
  on, and no way to revoke a key in devices already shipped.
- **Downgrade to an older signed release.** The version check can be
  switched off by any host with the force option, and there is no stored
  minimum version. An attacker with UART access can install a genuine old
  release that has a known flaw. Fixing this needs a monotonic counter that
  the force option cannot override.
- **Replay and denial of service.** A captured genuine image, or just its
  `START` request, can be sent again by anyone; with force set it makes the
  device erase its inactive slot. A host can also hold the device in update
  mode.
- **Tampering with boot metadata.** Slot states and the trial counter are
  protected by a CRC only. They decide which signed image runs, never
  whether an unsigned one does.
- **A hostile or compromised application.** Once the bootloader has jumped
  to it, the application runs with full privileges; nothing stops it from
  rewriting flash, the bootloader included.
- **Confidentiality.** Images are not encrypted and can be read off the
  wire or out of flash.
- **Fault injection.** The signature check is a single comparison with no
  hardening against voltage or clock glitching.

### Cost

The bootloader grew from about 4.5 KB to about 10 KB of its 32 KB region.
Every boot verifies the signature of each installed image, twice in the
current boot flow, and hashes the application in addition to the CRC pass.
The time this takes on real hardware has not been measured; it is the first
thing to check on an STM32 port, along with whether one verification fits
inside the watchdog timeout in recovery mode, where the watchdog is running
and cannot be fed part-way through a verification.
