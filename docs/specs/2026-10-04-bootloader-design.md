# Custom Bootloader and Firmware Update System — Design

Date: 2026-10-04
Author: Shayan Amjad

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
- An image that boots but never confirms itself is rolled back automatically.
- A power cut at any point of an update or metadata write leaves the device
  bootable.
- All of the above is covered by automated tests that run without hardware.

### Out of scope

- Cryptographic signatures, secure boot, and image encryption.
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
| Slot A | `0x00010000` | 256 KB | Header at +0, application at +0x200 |
| Slot B | `0x00050000` | 256 KB | Header at +0, application at +0x200 |
| RAM | `0x20000000` | 4 MB | Top 256 bytes reserved as no-init shared area |

The layout lives in one header (`core/layout.h`) shared by the bootloader, the
application linker scripts, and the host tool.

## 5. Image format

An image file is a 64-byte header followed by the application binary. In a
slot, the header is stored at the slot base and the application at
`slot_base + 0x200`; the bytes in between are unused.

The application starts with its vector table, and Cortex-M ignores the low
bits of the vector table address (`VTOR`), so the table must start on a
boundary at least as large as the table itself. An offset of 512 bytes covers
vector tables of up to 128 entries.

| Offset | Size | Field | Description |
|---|---|---|---|
| 0 | 4 | `magic` | `0x424F4F54` ("BOOT") |
| 4 | 2 | `header_version` | Currently 1 |
| 6 | 2 | `flags` | Reserved, 0 |
| 8 | 4 | `version` | Firmware version, `major<<24 | minor<<16 | patch` |
| 12 | 4 | `size` | Application size in bytes, header excluded |
| 16 | 4 | `load_addr` | Slot base address this image was linked for |
| 20 | 4 | `image_crc` | CRC32 of the application bytes |
| 24 | 36 | `reserved` | 0 |
| 60 | 4 | `header_crc` | CRC32 of bytes 0..59 |

All fields are little-endian. CRC32 is the IEEE 802.3 polynomial (same as zlib),
so the host tool and the target agree without custom code on the host.

An image is valid when: magic and header version match, header CRC matches,
`size` is at least 8 and fits the slot after the 0x200 offset, `load_addr` equals the base of the slot it
sits in, the image CRC matches, and the initial stack pointer and reset vector
in the vector table point into RAM and into the slot respectively.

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
| `START` | 64-byte image header + 1 byte options (bit 0 = force) | ACK after the target slot is erased, or NACK with reason |
| `DATA` | offset (4) + bytes | ACK with next expected offset, or NACK |
| `END` | none | ACK after full image validation and metadata update, or NACK |
| `ABORT` | none | ACK; target slot marked `EMPTY` |
| `BOOT` | none | ACK, then leave update mode and continue the boot flow |

Rules:

- `START` is rejected if the header is invalid, the image does not fit, the
  `load_addr` is not the target slot, or the version is not higher than the
  confirmed image (unless the force option is set by the host tool with
  `--force`).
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
  `BAD_IMAGE_CRC`, `BAD_VECTORS`
- Update: `VERSION_REJECTED`, `BAD_SEQUENCE`, `BAD_OFFSET`, `BAD_FRAME_CRC`,
  `TIMEOUT`, `NOT_STARTED`
- Flash: `FLASH_ERASE_FAILED`, `FLASH_WRITE_FAILED`, `META_CORRUPT`

The bootloader prints one line per boot, for example
`BOOT status=OK_TRIAL slot=B ver=1.1.0 attempts=2 reset=WDT`.

## 10. Host tool

`tools/fwtool.py`:

- `pack` — takes a raw application binary, version, and slot; writes an image
  file with the header.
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

- CRC32 and CRC16 against known vectors.
- Image validation: one test per rejection reason.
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

## 13. Repository layout

```
boot/        bootloader entry, startup code, linker script
core/        portable logic (crc, image, meta, slot, proto, update, layout.h)
hal/         hal.h, mps2/, host/
app/         demo application, startup code, linker script template
tools/       fwtool.py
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
