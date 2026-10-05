# Custom Bootloader Implementation Plan

**Goal:** Build a bare-metal C bootloader for Cortex-M (QEMU `mps2-an385`) with
A/B slots, image validation, UART firmware update, rollback, and watchdog
integration, fully tested without hardware.

**Architecture:** Portable decision logic lives in `core/` and never touches
hardware. It talks to a HAL (`hal/hal.h`) with two backends: `hal/mps2` for the
QEMU target and `hal/host` for native unit tests. `boot/` holds startup code
and the top-level boot flow; `app/` is a demo application; `tools/fwtool.py`
packs and uploads images.

**Tech Stack:** C11, `arm-none-eabi-gcc` 16 (Homebrew), GNU Make, QEMU 11
(`qemu-system-arm -M mps2-an385`), Python 3.9 standard library only.

**Spec:** `docs/specs/2026-10-04-bootloader-design.md`

## Global Constraints

- Target code: `-mcpu=cortex-m3 -mthumb -std=c11 -ffreestanding -nostdlib -Wall -Wextra -Werror -Os -g`.
- No libc and no libgcc on the target: no 64-bit division or modulo, no floating point. `memcpy`/`memset`/`memcmp` come from `boot/rt.c`.
- `core/` includes only `<stdint.h>`, `<stddef.h>`, `<stdbool.h>`, and its own headers plus `hal/hal.h`. No register access, no globals shared with `boot/`.
- All multi-byte fields are little-endian. CRC32 is IEEE 802.3 (zlib-compatible). CRC16 is CCITT-FALSE (poly 0x1021, init 0xFFFF).
- Flash sector size 4096 bytes. Erase gives 0xFF. Writes only clear bits; writing a byte that would need a 0→1 change returns an error.
- Memory map, image header (64 bytes), frame format, and status names are exactly as in the spec.
- Python code must run on Python 3.9 with no third-party packages (pyserial is imported lazily and only for real serial devices).
- Host unit tests build with the system `cc` using `-std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined`.
- Every task ends with `make test` passing and one commit. Commit messages are plain imperative sentences with no trailers.

## Review Focus

1. **Lost ACK / duplicated DATA frame** — a retransmitted frame must be acknowledged without writing flash twice. Pinned in Task 6.
2. **Power cut during a metadata write** — at every write step, one valid copy must remain and decode. Pinned in Task 4.
3. **Image header that lies about size** — `size` larger than the slot, zero, or more DATA than announced must be rejected, never written past the slot. Pinned in Tasks 3 and 6.
4. **Garbage on the UART** — random bytes, partial frames, and a frame with `len` > 256 must not hang or overflow the parser; it must resynchronise on the next SOF. Pinned in Task 5.
5. **Blank or random flash on first boot** — metadata all zeros or all 0xFF, slots with random bytes: the bootloader must reach recovery mode and report `NO_VALID_IMAGE`. Pinned in Tasks 4 and 9.

## File Structure

```
Makefile                    top-level: all, test, unit, qemu-test, run, clean
mk/target.mk                cross-compile rules shared by boot and app
core/status.h               status/error enum + names
core/layout.h               memory map constants
core/crc.{h,c}              crc32, crc16
core/image.{h,c}            header struct, image validation
core/meta.{h,c}             metadata load/store (two copies)
core/slot.{h,c}             boot slot selection, trial accounting, update target
core/proto.{h,c}            frame parser and encoder
core/update.{h,c}           update session state machine (START/DATA/END/ABORT)
core/shared.h               no-init RAM area shared between bootloader and app
hal/hal.h                   HAL interface
hal/host/hal_host.{h,c}     in-RAM flash with fault injection, scripted UART
hal/mps2/hal_mps2.c         CMSDK UART, watchdog, SysTick, flash-on-RAM
hal/mps2/mps2.h             register definitions
boot/startup.c              vector table, reset handler
boot/boot.ld                bootloader linker script
boot/rt.c                   memcpy, memset, memcmp
boot/main.c                 boot flow, update/recovery loop, jump
boot/log.{h,c}              tiny UART print helpers
app/main.c                  demo application
app/startup.c               app vector table, reset handler
app/app.ld.in               linker script template (slot base substituted)
tools/fwtool.py             pack, info, upload
tests/unit/test.h           minimal assert/test-runner macros
tests/unit/test_*.c         one file per core module
tests/qemu/harness.py       start QEMU, connect UART, helpers
tests/qemu/test_*.py        integration scenarios (unittest)
```

---

### Task 1: Toolchain and QEMU feasibility probe

Confirms the three assumptions the spec depends on before anything is built
on them.

**Files:**
- Create: `Makefile`, `mk/target.mk`, `hal/mps2/mps2.h`, `boot/startup.c`, `boot/boot.ld`, `boot/rt.c`, `tests/qemu/harness.py`, `tests/qemu/probe/probe.c`, `tests/qemu/test_probe.py`

**Produces:** a working cross build, `harness.Qemu` class, register header.

- [ ] **Step 1: Install tools**

```bash
brew install arm-none-eabi-gcc arm-none-eabi-binutils qemu
arm-none-eabi-gcc --version && qemu-system-arm --version
qemu-system-arm -M help | grep mps2-an385
```

- [ ] **Step 2: Register header `hal/mps2/mps2.h`**

```c
#define SYSCLK_HZ        25000000u
#define UART0_BASE       0x40004000u   /* DATA +0, STATE +4, CTRL +8, BAUDDIV +0x10 */
#define UART_STATE_TXFULL (1u << 0)
#define UART_STATE_RXFULL (1u << 1)
#define UART_CTRL_TXEN    (1u << 0)
#define UART_CTRL_RXEN    (1u << 1)
#define WDOG_BASE        0x40008000u   /* LOAD +0, VALUE +4, CTRL +8, INTCLR +0xC, LOCK +0xC00 */
#define WDOG_CTRL_INTEN   (1u << 0)
#define WDOG_CTRL_RESEN   (1u << 1)
#define WDOG_UNLOCK_KEY   0x1ACCE551u
#define SCB_VTOR         (*(volatile uint32_t *)0xE000ED08u)
#define SCB_AIRCR        (*(volatile uint32_t *)0xE000ED0Cu)
#define AIRCR_SYSRESETREQ 0x05FA0004u
#define SYST_CSR         (*(volatile uint32_t *)0xE000E010u)
#define SYST_RVR         (*(volatile uint32_t *)0xE000E014u)
#define SYST_CVR         (*(volatile uint32_t *)0xE000E018u)
#define REG32(addr)      (*(volatile uint32_t *)(addr))
```

- [ ] **Step 3: Startup, linker script, runtime**

`boot/boot.ld`: `MEMORY { FLASH (rx): ORIGIN = 0x00000000, LENGTH = 32K; RAM (rwx): ORIGIN = 0x20000000, LENGTH = 4M - 256 }`; sections `.vectors` (KEEP, first), `.text`, `.rodata`, `.data` (AT> FLASH, with `_sidata/_sdata/_edata`), `.bss` (`_sbss/_ebss`), `_estack = ORIGIN(RAM) + LENGTH(RAM)`.

`boot/startup.c`: vector table of 16 system entries + 32 IRQs in section `.vectors`; `Reset_Handler` copies `.data`, zeroes `.bss`, calls `main`; weak `Default_Handler` loops; `NMI_Handler`, `HardFault_Handler`, `SysTick_Handler` are weak aliases.

`boot/rt.c`: byte-loop `memcpy`, `memset`, `memcmp`, `memmove`.

- [ ] **Step 4: Probe firmware `tests/qemu/probe/probe.c`**

Uses a no-init word at `0x203FFF00` as a stage counter and prints over UART0:

1. Stage 0: write `0xC0FFEE01` to `0x00010000`, read back, print `W=OK` or `W=FAIL`; set stage 1; trigger `SYSRESETREQ`.
2. Stage 1: read `0x00010000`, print `P=OK` if still `0xC0FFEE01`; set stage 2; start the watchdog (unlock, LOAD = 12 500 000, CTRL = INTEN|RESEN) and loop forever.
3. Stage 2: print `WDT=OK` and `DONE`.

- [ ] **Step 5: Harness `tests/qemu/harness.py`**

```python
class Qemu:
    def __init__(self, kernel):          # picks a free TCP port, starts:
        # qemu-system-arm -M mps2-an385 -nographic -monitor none
        #   -serial tcp:127.0.0.1:PORT,server=on,wait=on -kernel KERNEL
        # then connects a socket (retry up to 5 s)
    def read_until(self, token: bytes, timeout=5.0) -> bytes   # raises TimeoutError with captured output
    def write(self, data: bytes) -> None
    def read_available(self, duration: float) -> bytes
    def close(self) -> None              # terminate QEMU, close socket; also __enter__/__exit__
```

- [ ] **Step 6: `tests/qemu/test_probe.py`** — asserts the output contains `W=OK`, `P=OK`, `WDT=OK`, `DONE` in that order within 10 s.

- [ ] **Step 7: Makefile** — `make probe` builds `build/probe.elf`; `make qemu-test` runs `python3 -m unittest discover -s tests/qemu -v`.

- [ ] **Step 8: Run** `make qemu-test`. Expected: 1 test passes. **If `W`, `P`, or `WDT` fails, stop and revise the spec** (fallback: back the slots with a QEMU pflash or file-backed memory device).

- [ ] **Step 9: Commit** — `Add cross build, QEMU harness, and platform probe`

---

### Task 2: Status codes, layout, CRC, host HAL, unit test runner

**Files:**
- Create: `core/status.h`, `core/layout.h`, `core/crc.h`, `core/crc.c`, `hal/hal.h`, `hal/host/hal_host.h`, `hal/host/hal_host.c`, `tests/unit/test.h`, `tests/unit/test_crc.c`, `tests/unit/test_hal_host.c`
- Modify: `Makefile` (`make unit`, `make test`)

**Produces:**

```c
/* core/status.h */
typedef enum {
    ST_OK = 0, ST_OK_TRIAL, ST_ROLLED_BACK, ST_NO_VALID_IMAGE, ST_WDT_RESET,
    ST_BAD_MAGIC = 0x10, ST_BAD_HEADER_CRC, ST_BAD_SIZE, ST_BAD_LOAD_ADDR,
    ST_BAD_IMAGE_CRC, ST_BAD_VECTORS,
    ST_VERSION_REJECTED = 0x20, ST_BAD_SEQUENCE, ST_BAD_OFFSET, ST_BAD_FRAME_CRC,
    ST_TIMEOUT, ST_NOT_STARTED,
    ST_FLASH_ERASE_FAILED = 0x30, ST_FLASH_WRITE_FAILED, ST_META_CORRUPT,
} status_t;
const char *status_name(status_t s);   /* static inline switch; "UNKNOWN" default */

/* core/layout.h */
#define FLASH_SECTOR_SIZE 0x1000u
#define BOOT_BASE   0x00000000u
#define BOOT_SIZE   0x00008000u
#define META0_ADDR  0x00008000u
#define META1_ADDR  0x00009000u
#define SLOT_A_BASE 0x00010000u
#define SLOT_B_BASE 0x00050000u
#define SLOT_SIZE   0x00040000u
#define SLOT_COUNT  2
#define RAM_BASE    0x20000000u
#define RAM_SIZE    0x00400000u
#define SHARED_ADDR (RAM_BASE + RAM_SIZE - 0x100u)
static inline uint32_t slot_base(int slot) { return slot == 0 ? SLOT_A_BASE : SLOT_B_BASE; }

/* core/crc.h */
uint32_t crc32_update(uint32_t crc, const void *data, uint32_t len); /* start with 0; zlib-compatible */
uint32_t crc32_flash(uint32_t addr, uint32_t len);                   /* reads via hal_flash_read in 64-byte chunks */
uint16_t crc16_ccitt(const void *data, uint32_t len);

/* hal/hal.h — exactly the spec's interface, plus: */
enum { HAL_RESET_POWER_ON = 0, HAL_RESET_SOFT, HAL_RESET_WDT };

/* hal/host/hal_host.h — test controls */
void     host_flash_reset(uint8_t fill);          /* whole 0..SLOT_B_BASE+SLOT_SIZE image */
uint8_t *host_flash_ptr(uint32_t addr);
void     host_flash_fail_after(int ops);          /* nth erase/write call fails after doing half its work; -1 = never */
int      host_flash_op_count(void);
void     host_uart_feed(const uint8_t *d, uint32_t n);   /* bytes returned by hal_uart_getc */
uint32_t host_uart_take(uint8_t *out, uint32_t max);     /* bytes written by hal_uart_putc */
void     host_time_advance(uint32_t ms);          /* hal_uart_getc on empty input advances time by timeout and returns -1 */
int      host_wdt_feeds(void);
void     host_set_reset_cause(uint32_t c);
```

CRC32 is bitwise (no table) to save flash: reflected poly `0xEDB88320`, `crc = ~crc` on entry and exit.

`tests/unit/test.h`: `TEST(name)` defines a function and registers it in a static array; `CHECK(cond)` and `CHECK_EQ(a, b)` print file:line and values and mark failure; `main` runs all tests, prints `N passed, M failed`, returns non-zero on failure. Each `test_*.c` builds into its own executable in `build/unit/`.

- [ ] **Step 1: Write failing tests**

`test_crc.c`:
- `crc32_update(0, "123456789", 9) == 0xCBF43926`
- `crc32_update(0, "", 0) == 0`
- incremental: crc of `"12345"` then `"6789"` equals `0xCBF43926`
- `crc16_ccitt("123456789", 9) == 0x29B1`
- `crc32_flash` over 300 bytes written into host flash equals `crc32_update` over the same buffer

`test_hal_host.c`:
- after `host_flash_reset(0x00)`, erase of sector at `SLOT_A_BASE` gives 4096 × `0xFF`
- erase with unaligned address or length returns `< 0`
- write `0x0F` over `0xFF` succeeds; then write `0xF0` over it fails (needs 0→1), memory unchanged
- write `0x0E` over `0x0F` succeeds
- erase or write outside `[META0_ADDR, SLOT_B_BASE + SLOT_SIZE)` returns `< 0` (bootloader region is protected)
- `host_flash_fail_after(1)`: second write call returns `< 0` and wrote only the first half of its bytes

- [ ] **Step 2:** `make unit` — expected: link errors / failures.
- [ ] **Step 3:** Implement `core/crc.c`, `hal/host/hal_host.c`.
- [ ] **Step 4:** `make unit` — expected: all pass under ASan/UBSan.
- [ ] **Step 5: Commit** — `Add status codes, layout, CRC, and host HAL with tests`

---

### Task 3: Image header and validation

**Files:** Create `core/image.h`, `core/image.c`, `tests/unit/test_image.c`, `tests/unit/fixtures.h`

**Consumes:** `crc32_update`, `crc32_flash`, `hal_flash_read`, layout.

**Produces:**

```c
#define IMAGE_MAGIC       0x424F4F54u
#define IMAGE_HEADER_SIZE 64u
#define IMAGE_HEADER_VER  1u
typedef struct {
    uint32_t magic; uint16_t header_version; uint16_t flags;
    uint32_t version; uint32_t size; uint32_t load_addr; uint32_t image_crc;
    uint8_t  reserved[36]; uint32_t header_crc;
} image_header_t;                                  /* _Static_assert sizeof == 64 */
#define IMAGE_VERSION(maj, min, pat) (((uint32_t)(maj) << 24) | ((uint32_t)(min) << 16) | (pat))

status_t image_check_header(const image_header_t *h, int slot);  /* magic, hdr ver, hdr crc, size, load_addr */
status_t image_validate_slot(int slot, image_header_t *out);     /* header + image crc + vectors; out may be NULL */

/* tests/unit/fixtures.h */
void fx_make_image(uint8_t *buf, uint32_t app_size, uint32_t version, int slot); /* header + app with valid vectors, deterministic body */
void fx_install_image(int slot, uint32_t app_size, uint32_t version);            /* erase slot + write via HAL */
```

Vector check: word 0 (initial SP) must satisfy `RAM_BASE < sp <= RAM_BASE + RAM_SIZE` and `sp % 4 == 0`; word 1 (reset vector) must have bit 0 set and `(pc & ~1)` inside `[slot_base + 64, slot_base + 64 + size)`. Minimum `size` is 8.

- [ ] **Step 1: Failing tests** (`test_image.c`), each starting from a valid installed image and mutating one thing:

| Mutation | Expected |
|---|---|
| none | `ST_OK`, `out->version` matches |
| magic byte flipped | `ST_BAD_MAGIC` |
| `header_version = 2` (header CRC recomputed) | `ST_BAD_MAGIC` |
| any header byte flipped, CRC not recomputed | `ST_BAD_HEADER_CRC` |
| `size = 0`, `size = 4`, `size = SLOT_SIZE - 63`, `size = 0xFFFFFFFF` (CRC recomputed) | `ST_BAD_SIZE` |
| `size = SLOT_SIZE - 64` exactly, valid | `ST_OK` |
| image for slot A installed in slot B | `ST_BAD_LOAD_ADDR` |
| one app byte flipped | `ST_BAD_IMAGE_CRC` |
| SP = 0, SP = `RAM_BASE + RAM_SIZE + 4`, SP odd (CRCs recomputed) | `ST_BAD_VECTORS` |
| reset vector even, reset vector outside image (CRCs recomputed) | `ST_BAD_VECTORS` |
| slot all `0xFF`; slot all `0x00` | `ST_BAD_MAGIC` |

- [ ] **Step 2:** `make unit` fails. **Step 3:** implement. **Step 4:** `make unit` passes.
- [ ] **Step 5: Commit** — `Add image header format and slot validation`

---

### Task 4: Boot metadata

**Files:** Create `core/meta.h`, `core/meta.c`, `tests/unit/test_meta.c`

**Produces:**

```c
typedef enum { SLOT_EMPTY = 0, SLOT_NEW, SLOT_TRIAL, SLOT_CONFIRMED, SLOT_BAD } slot_state_t;
#define META_MAGIC 0x4D455441u
#define META_TRIAL_ATTEMPTS 3
typedef struct {
    uint32_t magic; uint32_t seq;
    uint8_t  slot_state[SLOT_COUNT]; uint8_t trial_attempts_left; uint8_t active_slot;
    uint32_t last_boot_status;
    uint32_t crc;                      /* crc32 of all preceding bytes */
} meta_t;

bool     meta_load(meta_t *m);         /* true if a valid copy was found; newest valid copy wins */
status_t meta_store(meta_t *m);        /* increments seq, sets crc, writes the copy that is not the newest valid one */
void     meta_rebuild(meta_t *m);      /* validates both slots: valid → CONFIRMED, else EMPTY; seq 0; does not store */
```

A copy is valid when magic and CRC match and every `slot_state` ≤ `SLOT_BAD`, `active_slot < SLOT_COUNT`, `trial_attempts_left ≤ META_TRIAL_ATTEMPTS`. `meta_store` when no copy is valid writes copy 0. Sequence comparison is plain `>` (wrap is unreachable within flash lifetime).

- [ ] **Step 1: Failing tests**
  - flash all `0xFF` → `meta_load` false; flash all `0x00` → false; random bytes (fixed seed) → false
  - store then load returns identical fields, `seq == 1`
  - three stores: copies alternate (0, 1, 0), load returns `seq == 3`
  - corrupt the newest copy (flip a byte) → load returns the older one
  - valid CRC but `slot_state[0] = 9` → copy rejected
  - **power-cut sweep:** store a baseline (seq N); count the HAL ops of one more store; for each `k` in `0..ops-1`, restore the baseline flash, `host_flash_fail_after(k)`, call `meta_store` with changed fields, then `meta_load` must succeed and return either the baseline or the new record in full — never a mix and never failure
  - `meta_rebuild` with A valid, B blank → `{CONFIRMED, EMPTY}`, `active_slot == 0`; both blank → `{EMPTY, EMPTY}`
  - `meta_store` returns `ST_FLASH_ERASE_FAILED` / `ST_FLASH_WRITE_FAILED` when the HAL fails
- [ ] **Step 2–4:** fail, implement, pass.
- [ ] **Step 5: Commit** — `Add redundant boot metadata with power-fail safe writes`

---

### Task 5: Protocol framing

**Files:** Create `core/proto.h`, `core/proto.c`, `tests/unit/test_proto.c`

**Produces:**

```c
#define PROTO_SOF 0xA5u
#define PROTO_MAX_PAYLOAD 256u
#define PROTO_VERSION 1u
enum { PT_HELLO = 0x01, PT_START, PT_DATA, PT_END, PT_ABORT, PT_BOOT,
       PT_ACK = 0x80, PT_NACK = 0x81 };
typedef struct { uint8_t type, seq; uint16_t len; uint8_t payload[PROTO_MAX_PAYLOAD]; } frame_t;
typedef struct { uint8_t state; uint16_t idx; uint16_t crc_rx; frame_t f; } proto_rx_t;

void proto_rx_init(proto_rx_t *rx);
/* feed one byte; returns 1 when rx->f holds a complete valid frame, 0 if more
 * bytes are needed, -1 if a frame was dropped for bad CRC (parser already reset) */
int  proto_rx_byte(proto_rx_t *rx, uint8_t b);
/* writes SOF|type|seq|len|payload|crc16 to out (size ≥ len + 7); returns total length */
uint32_t proto_encode(uint8_t *out, uint8_t type, uint8_t seq, const void *payload, uint16_t len);
```

CRC16 covers type, seq, len (2 bytes), payload; transmitted little-endian. A `len` > 256 resets the parser to "wait for SOF" immediately.

- [ ] **Step 1: Failing tests**
  - encode then feed byte-by-byte → returns 1 on the last byte only; fields match (payload lengths 0, 1, 255, 256)
  - known vector: `proto_encode(HELLO, seq 7, no payload)` equals `A5 01 07 00 00` + CRC16 of `01 07 00 00` (computed in the test with `crc16_ccitt`)
  - flipped payload bit → -1, then a following good frame parses
  - 1000 random bytes (fixed seed, with `0xA5` removed) then a good frame → good frame parses
  - header with `len = 257` followed directly by a good frame → good frame parses
  - truncated frame (first 5 bytes) then a full good frame: the parser recovers by the second good frame at the latest
  - two frames back to back → two results
- [ ] **Step 2–4:** fail, implement, pass.
- [ ] **Step 5: Commit** — `Add UART frame parser and encoder`

---

### Task 6: Slot selection and update session

**Files:** Create `core/slot.h`, `core/slot.c`, `core/update.h`, `core/update.c`, `tests/unit/test_slot.c`, `tests/unit/test_update.c`

**Consumes:** `image_*`, `meta_*`, `frame_t`, fixtures.

**Produces:**

```c
/* core/slot.h */
typedef struct { int slot; status_t status; image_header_t hdr; } boot_choice_t;
/* Applies spec §7 steps 5–6 to *m (marks invalid slots BAD, NEW→TRIAL, decrements
 * attempts, exhausted TRIAL→BAD). Returns true and fills *c if a slot should be
 * booted; status is ST_OK, ST_OK_TRIAL, or ST_ROLLED_BACK. Returns false with
 * status ST_NO_VALID_IMAGE otherwise. Sets *dirty if *m changed. Does not store. */
bool slot_select(meta_t *m, boot_choice_t *c, bool *dirty);
int  slot_update_target(const meta_t *m);                 /* spec §8: slot not confirmed-and-best; default 0 */
bool slot_confirmed_version(const meta_t *m, uint32_t *v); /* highest version among valid CONFIRMED slots */
void slot_confirm_active(meta_t *m, bool *dirty);          /* TRIAL active slot → CONFIRMED */

/* core/update.h */
typedef struct {
    meta_t *meta; bool active; int slot; image_header_t hdr;
    uint32_t next_offset; uint32_t last_len;
} update_t;
void update_init(update_t *u, meta_t *m);
/* Handles one request frame and fills the response. Returns true if the
 * caller should leave update mode (BOOT). Stores metadata itself when needed. */
bool update_handle(update_t *u, const frame_t *req, frame_t *rsp);
```

`ROLLED_BACK` is reported when a TRIAL slot was marked BAD during this
selection and a CONFIRMED slot is booted instead.

Response payloads:
- ACK to HELLO (20 bytes): proto version (1), bootloader version major/minor/patch (3), `slot_state[2]` (2), target slot (1), active slot (1), version A (4), version B (4; 0 if the slot is invalid), last boot status (4).
- ACK to START/END/ABORT/BOOT: empty. ACK to DATA: next expected offset (4).
- NACK: status code (4).

DATA payload: offset (4) + 1..252 data bytes. Slot erase happens in START (whole slot, sector by sector, feeding the watchdog each sector); the header is written last, in END, after the body CRC is verified in flash — so a partially written slot never has a valid header.

- [ ] **Step 1: Failing tests — `test_slot.c`**

| Metadata / flash | Expected |
|---|---|
| A CONFIRMED valid v1, B EMPTY | boot A, `ST_OK`, not dirty |
| A CONFIRMED v1, B NEW valid v2 | boot B, `ST_OK_TRIAL`, B → TRIAL, attempts 2, dirty |
| same, called 3 more times | boots B twice more (attempts 1, 0), then B → BAD, boot A, `ST_ROLLED_BACK` |
| after rollback, called again | boot A, `ST_OK` |
| A CONFIRMED v1, B CONFIRMED v2 | boot B |
| A CONFIRMED but corrupted, B CONFIRMED | A → BAD, boot B |
| A NEW but corrupted, B CONFIRMED | A → BAD, boot B, `ST_OK` |
| both EMPTY | false, `ST_NO_VALID_IMAGE` |
| TRIAL with attempts 0 and no other slot | BAD, false, `ST_NO_VALID_IMAGE` |
| `slot_update_target`: A CONFIRMED → 1; B CONFIRMED → 0; both CONFIRMED v1/v2 → 0; none → 0; A TRIAL + none confirmed → 1 |
| `slot_confirm_active`: TRIAL → CONFIRMED dirty; CONFIRMED → unchanged, not dirty |

- [ ] **Step 2: Failing tests — `test_update.c`** (helper `send(type, payload)` builds a frame and returns the response)

  - HELLO on blank device → ACK, states EMPTY/EMPTY, target 0
  - full transfer of a 10 000-byte image in 252-byte chunks → all ACKs, next offsets increase; after END the slot validates, state is NEW, metadata stored
  - DATA / END before START → NACK `ST_NOT_STARTED`
  - START with image linked for the non-target slot → NACK `ST_BAD_LOAD_ADDR`
  - START with corrupted header → NACK `ST_BAD_HEADER_CRC`; with `size` > slot → NACK `ST_BAD_SIZE`
  - START with version equal to or lower than confirmed → NACK `ST_VERSION_REJECTED`; same with options bit 0 set → ACK
  - START payload of 64 bytes (no options byte) is accepted as options = 0; other lengths → NACK `ST_BAD_SIZE`
  - **repeated DATA** (same offset and length as the previous frame) → ACK with the same next offset, and `host_flash_op_count()` unchanged
  - DATA with a gap or an older offset → NACK `ST_BAD_OFFSET`, session still active, correct frame then accepted
  - **DATA running past the announced size** → NACK `ST_BAD_SIZE`, nothing written
  - END with bytes missing → NACK `ST_BAD_SIZE`; slot EMPTY
  - END after a body byte was altered in transit → NACK `ST_BAD_IMAGE_CRC`; slot EMPTY and header area still erased
  - ABORT mid-transfer → ACK; slot EMPTY; confirmed slot untouched and still validates
  - START while a TRIAL slot is the target → allowed, state becomes EMPTY then NEW after END
  - flash failure during START erase → NACK `ST_FLASH_ERASE_FAILED`; during DATA → NACK `ST_FLASH_WRITE_FAILED`
  - BOOT → ACK and returns true
  - unknown type → NACK `ST_BAD_SEQUENCE`

- [ ] **Step 3–5:** fail, implement, pass.
- [ ] **Step 6: Commit** — `Add slot selection, trial accounting, and update session`

---

### Task 7: Target HAL and bootloader main

**Files:** Create `core/shared.h`, `hal/mps2/hal_mps2.c`, `boot/log.h`, `boot/log.c`, `boot/main.c`; modify `Makefile`, `mk/target.mk`

**Produces:**

```c
/* core/shared.h — struct at SHARED_ADDR, survives reset */
#define SHARED_MAGIC      0x53484152u
#define SHARED_REQ_NONE   0u
#define SHARED_REQ_CONFIRM 0xC0F1C0F1u
#define SHARED_REQ_STAY    0x57A157A1u
#define SHARED_RUN_NONE 0u
#define SHARED_RUN_APP  0xA9900001u     /* set by bootloader just before the jump */
#define SHARED_RUN_SOFT 0x50F70001u     /* set by hal_system_reset */
typedef struct {
    uint32_t magic;
    uint32_t request;        /* app → bootloader */
    uint32_t run_marker;     /* reset-cause inference */
    uint32_t boot_slot;      /* bootloader → app */
    uint32_t boot_slot_state;
    uint32_t boot_version;
} shared_t;
#define SHARED ((volatile shared_t *)SHARED_ADDR)
```

`hal_mps2.c`:
- UART: `BAUDDIV = SYSCLK_HZ / 115200`, `CTRL = TXEN | RXEN`; `putc` waits for `!TXFULL`; `getc` polls `RXFULL` until `hal_time_ms()` deadline.
- Time: SysTick at 1 kHz (`RVR = 24999`, `CSR = 7`), `SysTick_Handler` increments a `volatile uint32_t`.
- Watchdog: unlock, `LOAD = (timeout_ms / 2) * (SYSCLK_HZ / 1000)`, `CTRL = INTEN | RESEN`, lock. Feed = unlock, write `INTCLR`, lock. `NMI_Handler` returns without clearing so the second expiry resets.
- Reset cause: computed once in `hal_init()` from `SHARED->run_marker` (`APP` → WDT, `SOFT` → SOFT, else POWER_ON; if `magic` is wrong the whole struct is zeroed first), then the marker is cleared.
- Flash: bounds check against `[META0_ADDR, SLOT_B_BASE + SLOT_SIZE)`, sector alignment for erase, bit-clear rule checked byte by byte before writing.
- `hal_system_reset`: set marker `SOFT`, write `AIRCR_SYSRESETREQ`, loop.

`boot/main.c` flow (spec §7):

```c
int main(void) {
    hal_init(); hal_uart_init();
    uint32_t cause = hal_reset_cause();
    uint32_t req = SHARED->request; SHARED->request = SHARED_REQ_NONE;
    meta_t m; bool dirty = false;
    if (!meta_load(&m)) { meta_rebuild(&m); dirty = true; }
    if (req == SHARED_REQ_CONFIRM) slot_confirm_active(&m, &dirty);
    bool stay = (req == SHARED_REQ_STAY);
    for (;;) {
        if (update_mode(&m, stay ? 10000 : 300, /*recovery=*/false)) dirty = false; /* session stores meta itself */
        boot_choice_t c;
        if (slot_select(&m, &c, &dirty)) {
            status_t st = (cause == HAL_RESET_WDT && c.status == ST_OK) ? ST_WDT_RESET : c.status;
            m.active_slot = c.slot; if (m.last_boot_status != st) { m.last_boot_status = st; dirty = true; }
            if (dirty) meta_store(&m);
            log_boot(st, &c, &m, cause);
            jump_to_app(&c, &m);                    /* does not return */
        }
        m.last_boot_status = ST_NO_VALID_IMAGE; meta_store(&m);
        log_boot(ST_NO_VALID_IMAGE, NULL, &m, cause);
        hal_wdt_start(2000);
        update_mode(&m, 0, /*recovery=*/true);       /* returns only after BOOT */
        stay = false; dirty = false;
    }
}
```

`update_mode(m, idle_ms, recovery)`: reads bytes with `hal_uart_getc(&b, 10)`, feeds `proto_rx_byte`; on a frame calls `update_handle`, encodes and sends the response, resets the idle timer; feeds the watchdog every loop; a `-1` from the parser sends NACK `ST_BAD_FRAME_CRC`. Returns when idle time expires (non-recovery, and only if no session is active or the session idle for 10 s) or on BOOT. Once any valid frame has been received the idle limit becomes 10 000 ms.

`jump_to_app`: fill `SHARED` boot info, set `run_marker = SHARED_RUN_APP`, start the 2 s watchdog, disable SysTick (`CSR = 0`) and clear its pending bit, disable interrupts, set `SCB_VTOR = slot_base + 64`, load MSP from vector 0, re-enable interrupts, branch to vector 1 (inline asm: `msr msp, r0; bx r1`).

Log line format (spec §9): `BOOT status=<NAME> slot=<A|B|-> ver=<M.m.p> attempts=<n> reset=<POR|SOFT|WDT>\r\n`.

Bootloader version constant: `BL_VERSION_MAJOR 1, MINOR 0, PATCH 0` in `boot/main.c`, passed to `update_init` consumers through `update.h` extern `const uint8_t bl_version[3]` (defined in `boot/main.c` and in the unit test file).

- [ ] **Step 1: Failing integration test `tests/qemu/test_boot.py`** — start QEMU with `build/boot.elf` only (blank slots); expect `BOOT status=NO_VALID_IMAGE slot=- ` within 3 s; then send a HELLO frame and expect an ACK frame with states EMPTY/EMPTY. The test contains a small frame encoder/decoder imported from `tools/fwtool.py` (created in Task 8; for this task put `encode_frame`/`read_frame`/`crc16` in `tools/fwtool.py` already).
- [ ] **Step 2:** `make qemu-test` fails (no `boot.elf`).
- [ ] **Step 3:** Implement; `make all` builds `build/boot.elf` and checks `arm-none-eabi-size` text+data ≤ 32768 (Makefile fails otherwise).
- [ ] **Step 4:** `make test` passes (unit + QEMU).
- [ ] **Step 5: Commit** — `Add QEMU HAL and bootloader boot flow with recovery mode`

---

### Task 8: Demo application and host tool

**Files:** Create `app/main.c`, `app/startup.c`, `app/app.ld.in`, `tools/fwtool.py`, `tests/qemu/test_update.py`, `tests/unit/test_fwtool.py`; modify `Makefile`

**Produces:**
- `make all` builds, for versions `1.0.0` and `1.1.0` and slots `a`/`b`: `build/app-good-<ver>-<slot>.img`; plus `build/app-noconfirm-1.2.0-<slot>.img`. Linker script generated with `sed` from `app.ld.in` (`@ORIGIN@` = slot base + 64, length = `SLOT_SIZE - 64`).
- App behaviour (`good`): prints `APP v<M.m.p> slot=<A|B> state=<TRIAL|CONFIRMED>\r\n`; if state is TRIAL, sets `SHARED->request = SHARED_REQ_CONFIRM`, sets `run_marker = SHARED_RUN_SOFT`, resets; otherwise loops: feed watchdog, print `tick\r\n` once per second (SysTick), and on receiving byte `'U'` set `SHARED_REQ_STAY` and reset. Version is compiled in with `-DAPP_VERSION_MAJOR=…`.
- App behaviour (`noconfirm`, `-DAPP_NOCONFIRM`): prints the banner then loops forever without feeding the watchdog.
- `fwtool.py`:

```
fwtool.py pack   --bin app.bin --version 1.1.0 --slot a -o app.img
fwtool.py info   --port tcp:127.0.0.1:5555 | /dev/tty.usbserial-X
fwtool.py upload --port … --image-a a.img --image-b b.img [--force] [--boot]
```

  Module API used by tests: `crc16(data)`, `encode_frame(type, seq, payload)`, `read_frame(transport, timeout)`, `pack_image(app_bytes, version_tuple, slot)`, `Device(transport)` with `hello(retries)`, `upload(image_bytes, force=False)`, `boot()`, `enter_bootloader()` (sends `b'U'` then polls HELLO every 50 ms for up to 5 s). `upload` retries each frame up to 5 times on timeout or `BAD_FRAME_CRC` and raises `UpdateError(status_name)` on any other NACK. Exit code 0 on success, 1 on error with the status name printed.

- [ ] **Step 1: Failing tests**
  - `tests/unit/test_fwtool.py` (Python `unittest`, no QEMU): `crc16(b"123456789") == 0x29B1`; `pack_image` output is 64 + len(app) bytes, magic at offset 0, `zlib.crc32(app)` at offset 20, header CRC valid; frame encode/decode round trip against a fake transport.
  - `tests/qemu/test_update.py`:
    1. *Provision and confirm:* blank device → upload `good-1.0.0` → BOOT → log shows `status=OK_TRIAL slot=A ver=1.0.0`, `APP v1.0.0 slot=A state=TRIAL`, then after the confirm reset `status=OK slot=A` and `state=CONFIRMED`, then `tick`.
    2. *Update:* continue: `enter_bootloader`, upload `good-1.1.0` (tool picks the B image), BOOT → `APP v1.1.0 slot=B state=CONFIRMED` eventually; `info` shows both CONFIRMED, active B.
- [ ] **Step 2:** fails. **Step 3:** implement. **Step 4:** `make test` passes.
- [ ] **Step 5: Commit** — `Add demo application, firmware packaging and upload tool`

---

### Task 9: Failure-path integration tests

**Files:** Create `tests/qemu/test_failures.py`; fix whatever they uncover.

Each test provisions `good-1.0.0` in slot A first (shared helper in `harness.py`: `provision(q) -> Device`).

- [ ] **Step 1: Write tests**
  1. *Corrupted image:* flip one body byte of `good-1.1.0-b.img` → upload raises `UpdateError("BAD_IMAGE_CRC")`; BOOT → `APP v1.0.0 slot=A`.
  2. *Interrupted transfer:* send START and half the DATA frames, then stop; wait > 10 s idle timeout → device boots `APP v1.0.0 slot=A`; `info` shows B EMPTY.
  3. *Downgrade:* with 1.1.0 confirmed in B, uploading 1.0.0 raises `UpdateError("VERSION_REJECTED")`; with `force=True` it succeeds and boots `v1.0.0 slot=A`.
  4. *Rollback:* upload `noconfirm-1.2.0` → log shows three `status=OK_TRIAL slot=B` lines with `attempts=2`, `1`, `0`, the later ones with `reset=WDT`, then `status=ROLLED_BACK slot=A ver=1.0.0` and `APP v1.0.0`; `info` shows B BAD. Allow 15 s.
  5. *Garbage on the line:* during the boot window send 2 KB of random bytes including `0xA5` values → device still boots the app within 12 s.
  6. *Wrong-slot image:* upload the A-linked image when the target is B → `UpdateError("BAD_LOAD_ADDR")`.
  7. *Recovery:* blank device stays in recovery for 12 s (no boot line other than `NO_VALID_IMAGE`, still answers HELLO), and is not reset by its own watchdog.
- [ ] **Step 2:** run; fix defects found (each fix gets a unit test in the owning module where the logic is in `core/`).
- [ ] **Step 3:** `make test` passes three times in a row (flakiness check).
- [ ] **Step 4: Commit** — `Add failure-path integration tests`

---

### Task 10: Documentation and CI

**Files:** Modify `README.md`; create `docs/usage.md`, `.github/workflows/ci.yml`

- [ ] **Step 1:** README: overview, feature list, architecture diagram (from the spec), memory map table, boot-flow diagram, quick start (`brew install …`, `make test`, `make run` demo walkthrough with real captured log output of an update and of a rollback), repository layout, porting notes, limitations.
- [ ] **Step 2:** `docs/usage.md`: `fwtool.py` commands, protocol reference, status-code table.
- [ ] **Step 3:** `make run` target: starts QEMU with the UART on `tcp:127.0.0.1:5555` and prints the `fwtool.py` commands to try.
- [ ] **Step 4:** CI workflow on `ubuntu-latest`: `apt-get install gcc-arm-none-eabi qemu-system-arm`, then `make test`.
- [ ] **Step 5:** `make clean && make test` passes locally; push and confirm the CI run is green.
- [ ] **Step 6: Commit** — `Add documentation and CI`
