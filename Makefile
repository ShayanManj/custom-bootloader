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

.PHONY: all test unit qemu-test probe clean
all: probe

probe: $(BUILD)/probe.elf

$(BUILD)/probe.elf: tests/qemu/probe/probe.c $(RT_SRC) boot/boot.ld hal/mps2/mps2.h
	@mkdir -p $(BUILD)
	$(TCC) $(TFLAGS) $(TLDFLAGS) -T boot/boot.ld -o $@ tests/qemu/probe/probe.c $(RT_SRC)

test: unit qemu-test

unit:

qemu-test: all
	cd tests/qemu && python3 -m unittest discover -v -p 'test_*.py'

clean:
	rm -rf $(BUILD)
