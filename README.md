# Custom Bootloader and Firmware Update System

A bootloader for ARM Cortex-M written in bare-metal C, with no vendor HAL and
no C library. It verifies the signature of application firmware before
starting it, accepts firmware updates over UART, and recovers on its own from
updates that fail.

It runs on QEMU's `mps2-an385` machine (Cortex-M3), so everything here can be
built and tested without hardware. Hardware access is isolated behind a small
HAL, ready for an STM32 backend.

## Features

- **A/B firmware slots.** An update is written to the slot that is not in
  use. The running image is never erased.
- **Signed firmware.** Images are signed with ECDSA P-256 over SHA-256. The
  bootloader holds only the public key, checks the signature on every boot,
  and refuses an unsigned or altered update before it erases anything.
- **Image validation.** Every boot also checks the header CRC, the image
  CRC-32, the slot the image was linked for, and that the stack pointer and
  reset vector point somewhere sensible.
- **Firmware update over UART.** A framed, checksummed protocol with
  acknowledgements, retransmission, and a Python host tool.
- **Version checking.** Downgrades are refused unless explicitly forced.
- **Trial boot and rollback.** A new image must confirm itself. If it hangs
  or crashes, the watchdog resets the device, and after three failed starts
  the bootloader returns to the previous image.
- **Power-fail safety.** Boot metadata is stored in two copies; a power cut
  during an update or a metadata write always leaves a bootable device.
- **Recovery mode.** With no valid image, the bootloader waits on the UART
  for one.
- **Boot status codes.** One line per boot on the UART, and the last status
  is kept in flash for the host tool to read.

## Boot flow

```
                 Reset
                   │
                   ▼
        Read reset cause, metadata,
        request left by application
                   │
                   ▼
        Host on UART within 300 ms? ──yes──▶ Update mode ──┐
                   │ no                                    │
                   ▼ ◀──────────────────────────────────────┘
        Pending update (NEW/TRIAL)?
          │ yes                 │ no
          ▼                     ▼
   Attempts left?        Confirmed image valid?
    │ yes     │ no         │ yes        │ no
    │         ▼            │            ▼
    │   Mark slot BAD ─────┤       Recovery mode
    │   (rollback)         │       (wait for upload)
    ▼                      ▼
   Start watchdog, set vector table, jump to application
                   │
                   ▼
   Application confirms itself and feeds the watchdog
```

## Memory map

| Region | Start | Size |
|---|---|---|
| Bootloader | `0x00000000` | 32 KB (uses about 10 KB) |
| Metadata copy 0 | `0x00008000` | 4 KB |
| Metadata copy 1 | `0x00009000` | 4 KB |
| Slot A | `0x00010000` | 256 KB |
| Slot B | `0x00050000` | 256 KB |

Inside a slot, a 64-byte image header sits at the base, the 64-byte signature
after it, and the application at offset `0x200`. The gap exists because the application begins with its vector
table, and Cortex-M ignores the low bits of the vector table address (`VTOR`):
a table that is not on a large enough boundary is silently read from the wrong
place, and the first interrupt crashes the application.

## Quick start

Requirements (macOS, Homebrew):

```
brew install arm-none-eabi-gcc arm-none-eabi-binutils qemu
```

On Debian/Ubuntu: `apt install gcc-arm-none-eabi qemu-system-arm`.
Python 3.9 or newer is needed for the host tool and tests, with the
`cryptography` package for signing (`pip install cryptography`, or
`apt install python3-cryptography`).

The signature check uses [micro-ecc](https://github.com/kmackay/micro-ecc),
included as a git submodule:

```
git submodule update --init
make test     # unit tests on the host + integration tests in QEMU
```

The first build creates a development signing key in `keys/`, which git
ignores. See [Signed firmware](#signed-firmware).

### Try it by hand

Terminal 1 starts a blank device with its UART on TCP port 5555:

```
make run
```

Terminal 2:

```
$ P=tcp:127.0.0.1:5555
$ python3 tools/fwtool.py info --port $P
bootloader 1.1.0, protocol 2
slot A: EMPTY     version -
slot B: EMPTY     version -
next update goes to slot A
last boot status: NO_VALID_IMAGE

$ python3 tools/fwtool.py upload --port $P --boot \
      --image-a build/app-good-1.0.0-a.img --image-b build/app-good-1.0.0-b.img
uploading version 1.0.0 to slot A
836 / 836 bytes
upload complete
device is booting the new image

$ python3 tools/fwtool.py monitor --port $P
tick
tick
^C
```

Upload version 1.1.0 the same way and the device log (seen with `monitor`)
shows the new image starting on trial, confirming itself, and becoming the
active one:

```
BOOT status=OK_TRIAL slot=B ver=1.1.0 attempts=2 reset=SOFT
APP v1.1.0 slot=B state=TRIAL
BOOT status=OK slot=B ver=1.1.0 attempts=0 reset=SOFT
APP v1.1.0 slot=B state=CONFIRMED
tick
```

### Rollback

`build/app-noconfirm-1.2.0-*.img` is a deliberately broken update: it starts
but never confirms itself and never feeds the watchdog. Uploading it produces:

```
BOOT status=OK_TRIAL slot=A ver=1.2.0 attempts=2 reset=SOFT
APP v1.2.0 slot=A state=TRIAL
BOOT status=OK_TRIAL slot=A ver=1.2.0 attempts=1 reset=WDT
APP v1.2.0 slot=A state=TRIAL
BOOT status=OK_TRIAL slot=A ver=1.2.0 attempts=0 reset=WDT
APP v1.2.0 slot=A state=TRIAL
BOOT status=ROLLED_BACK slot=B ver=1.1.0 attempts=0 reset=WDT
APP v1.1.0 slot=B state=CONFIRMED
tick
```

Three watchdog resets, then the bootloader marks the slot bad and returns to
the previous image without any help from the host.

## Signed firmware

Every image carries an ECDSA P-256 signature. The host tool signs with a
private key when it packs an image, and the bootloader is built with the
matching public key:

```
python3 tools/fwtool.py keygen -o keys/dev-signing-key.pem     # once; make does this
python3 tools/fwtool.py pack --bin app.bin --version 1.1.0 --slot b \
      --key keys/dev-signing-key.pem -o app-b.img
```

The image header holds the SHA-256 of the application, and the signature
covers the header. So one signature protects the application, its version
and the slot it is for, and the bootloader can check it from the first
request of an upload, before the slot is erased.

An image packed with any other key is turned away, and the device keeps what
it has:

```
$ python3 tools/fwtool.py keygen -o other.pem
$ python3 tools/fwtool.py pack --bin build/app-good-1.1.0-b.bin --version 1.1.0 \
      --slot b --key other.pem -o forged-b.img
$ python3 tools/fwtool.py upload --port $P --image-b forged-b.img
uploading version 1.1.0 to slot B
error: BAD_SIGNATURE

$ python3 tools/fwtool.py info --port $P
bootloader 1.1.0, protocol 2
slot A: CONFIRMED version 1.0.0 (active)
slot B: EMPTY     version -
next update goes to slot B
last boot status: OK
```

To build with your own key, run `make SIGN_KEY=path/to/key.pem`. The
bootloader build needs only the public half, so `SIGN_KEY` may point at a
public key file when the private key is kept elsewhere; packing images then
has to happen where the private key is.

What signing does and does not protect against is set out in the
[threat model](docs/specs/2026-10-04-bootloader-design.md#15-firmware-signing-and-threat-model).

## How it is organised

```
boot/        startup code, linker script, boot flow (main.c)
core/        portable logic, no hardware access:
               crc      CRC-32 and CRC-16
               sha256   SHA-256
               image    image header, signature check and validation
               meta     redundant boot metadata
               slot     which slot to boot, trial accounting, update target
               proto    UART frame parser and encoder
               update   update session (START / DATA / END / ABORT)
hal/         hal.h and its backends: mps2 (QEMU target), host (unit tests)
app/         demo application
tools/       fwtool.py: keygen, pubkey, pack, info, upload, monitor
third_party/ micro-ecc (git submodule): ECDSA P-256 verification
tests/unit/  host unit tests for core/ and for the host tool
tests/qemu/  integration tests that run the real binaries in QEMU
docs/        design, protocol and usage reference
```

Everything in `core/` is compiled twice: for the target, and natively for the
unit tests against a simulated flash that enforces real flash rules
(sector erase, writes that only clear bits) and can cut power in the middle of
any operation.

## Testing

`make test` runs:

- **Unit tests** (C, with AddressSanitizer and UBSan): SHA-256 against the
  standard vectors, every image rejection reason, signatures from the wrong
  key, damaged or missing signatures, headers and applications changed after
  signing, metadata recovery with a power cut injected at each flash
  operation, slot selection for each combination of slot states, the frame
  parser against noise and corrupt frames, and the update session including
  lost acknowledgements, out-of-order data, and flash failures.
- **Host tool tests** (Python), which check signing against an independent
  verifier and that the tool's constants match the firmware headers.
- **Integration tests** in QEMU: first install, update, corrupted image,
  interrupted transfer, refused and forced downgrade, wrong-slot image,
  rollback of an image that never confirms, garbage on the UART during boot,
  and recovery mode on a blank device. For signing: an image from another
  key, a damaged signature, an application patched with its checksums
  repaired, and an old image relabelled as a new version are all refused
  without disturbing the installed firmware.

## The application's side

An application built for this bootloader has three duties, shown in
[app/main.c](app/main.c):

1. Feed the watchdog. The bootloader starts it (2 s) just before the jump.
2. Confirm a new image once it knows it works, by leaving a request in a
   small RAM area that survives reset and resetting. Only the bootloader
   writes flash metadata, so the application needs no flash driver.
3. Optionally, reset into the bootloader's update mode on request.

Applications execute in place, so each one is linked once per slot. The host
tool asks the device which slot the next update goes to and sends the
matching image.

## Porting to a real board

Add a directory under `hal/` that implements [hal/hal.h](hal/hal.h) for the
device (flash erase and program, UART, watchdog, reset cause, tick), adjust
the addresses in [core/layout.h](core/layout.h) and the linker scripts to its
flash sector map, and build with that backend. Nothing in `core/` or
`boot/main.c` touches hardware.

## Limitations

- Signing stops firmware from an unknown source being installed over the
  UART. It is not full secure boot: nothing here stops someone with a debug
  probe from replacing the bootloader or its public key, a host can still
  force a downgrade to an older signed image, there is one key with no way to
  revoke it, and images are not encrypted. See the
  [threat model](docs/specs/2026-10-04-bootloader-design.md#15-firmware-signing-and-threat-model).
- Every boot verifies the signature of each installed image, twice in the
  current boot flow (before and after the window for a host). That is quick
  in QEMU; on a real Cortex-M3 it adds boot time that has not been measured
  yet.
- On QEMU the "flash" lives in RAM, so its contents last only as long as the
  QEMU process. The first image is installed over the UART in recovery mode.
- The MPS2 board has no reset-cause register; the watchdog reset cause is
  inferred from a marker in RAM. A real port would read the hardware register.

## Documentation

- [Design](docs/specs/2026-10-04-bootloader-design.md)
- [Host tool, protocol and status codes](docs/usage.md)
