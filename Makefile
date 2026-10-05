# Custom bootloader build.
#   make all        build everything for the target
#   make test       run unit tests and QEMU integration tests
#   make unit       host unit tests only
#   make qemu-test  QEMU integration tests only

BUILD  := build
CROSS  := arm-none-eabi-
TCC    := $(CROSS)gcc
TFLAGS := -mcpu=cortex-m3 -mthumb -std=c11 -ffreestanding -nostdlib \
          -Wall -Wextra -Werror -Os -g -ffunction-sections -fdata-sections \
          -fno-tree-loop-distribute-patterns -I.
TLDFLAGS := -Wl,--gc-sections -Wl,--no-warn-rwx-segments

RT_SRC := boot/startup.c boot/rt.c

BOOT_SRC := boot/main.c boot/log.c $(RT_SRC) hal/mps2/hal_mps2.c $(wildcard core/*.c)
TARGET_HDR := $(wildcard core/*.h boot/*.h hal/*.h hal/mps2/*.h)

.PHONY: all test unit qemu-test probe clean
all: probe $(BUILD)/boot.elf

# The linker script limits the bootloader to its 32 KB region; a build that
# outgrows it fails to link.
$(BUILD)/boot.elf: $(BOOT_SRC) $(TARGET_HDR) boot/boot.ld
	@mkdir -p $(BUILD)
	$(TCC) $(TFLAGS) $(TLDFLAGS) -T boot/boot.ld -Wl,-Map=$(BUILD)/boot.map -o $@ $(BOOT_SRC)
	@$(CROSS)size $@

probe: $(BUILD)/probe.elf

$(BUILD)/probe.elf: tests/qemu/probe/probe.c $(RT_SRC) boot/boot.ld hal/mps2/mps2.h
	@mkdir -p $(BUILD)
	$(TCC) $(TFLAGS) $(TLDFLAGS) -T boot/boot.ld -o $@ tests/qemu/probe/probe.c $(RT_SRC)

test: unit qemu-test

# Host unit tests: each tests/unit/test_*.c becomes its own executable,
# linked with all of core/ and the host HAL.
HCC      := cc
HFLAGS   := -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -I. -Itests/unit
CORE_SRC := $(wildcard core/*.c)
CORE_HDR := $(wildcard core/*.h) hal/hal.h hal/host/hal_host.h $(wildcard tests/unit/*.h)
UNIT_BIN := $(patsubst tests/unit/%.c,$(BUILD)/unit/%,$(wildcard tests/unit/test_*.c))

$(BUILD)/unit/%: tests/unit/%.c $(CORE_SRC) hal/host/hal_host.c $(CORE_HDR)
	@mkdir -p $(BUILD)/unit
	$(HCC) $(HFLAGS) -o $@ $< $(CORE_SRC) hal/host/hal_host.c

unit: $(UNIT_BIN)
	@for t in $(UNIT_BIN); do ./$$t || exit 1; done

qemu-test: all
	cd tests/qemu && python3 -m unittest discover -v -p 'test_*.py'

clean:
	rm -rf $(BUILD)
