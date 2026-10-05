# Custom bootloader build.
#   make all        build everything for the target
#   make test       run unit tests and QEMU integration tests
#   make unit       host unit tests only
#   make qemu-test  QEMU integration tests only
#   make run        start the bootloader in QEMU for manual use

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

APP_SRC := app/main.c boot/log.c $(RT_SRC) hal/mps2/hal_mps2.c

# Demo application images: <variant>-<version>-<slot>.
APP_IMAGES := good-1.0.0-a good-1.0.0-b good-1.1.0-a good-1.1.0-b \
              noconfirm-1.2.0-a noconfirm-1.2.0-b
APP_IMG := $(APP_IMAGES:%=$(BUILD)/app-%.img)

.PHONY: all test unit qemu-test probe run clean
all: probe $(BUILD)/boot.elf $(APP_IMG)

# Applications execute in place, so each one is linked once per slot, at
# slot base + IMAGE_APP_OFFSET (core/image.h).
$(BUILD)/app-a.ld: app/app.ld.in
	@mkdir -p $(BUILD)
	sed 's/@ORIGIN@/0x00010200/' $< > $@

$(BUILD)/app-b.ld: app/app.ld.in
	@mkdir -p $(BUILD)
	sed 's/@ORIGIN@/0x00050200/' $< > $@

# $(1) variant, $(2) major, $(3) minor, $(4) patch, $(5) slot, $(6) extra flags
define APP_RULE
$(BUILD)/app-$(1)-$(2).$(3).$(4)-$(5).elf: $(APP_SRC) $(TARGET_HDR) $(BUILD)/app-$(5).ld
	$(TCC) $(TFLAGS) $(TLDFLAGS) $(6) -DAPP_VERSION_MAJOR=$(2) -DAPP_VERSION_MINOR=$(3) \
	    -DAPP_VERSION_PATCH=$(4) -T $(BUILD)/app-$(5).ld -o $$@ $(APP_SRC)

$(BUILD)/app-$(1)-$(2).$(3).$(4)-$(5).img: $(BUILD)/app-$(1)-$(2).$(3).$(4)-$(5).elf tools/fwtool.py
	$(CROSS)objcopy -O binary $$< $$(basename $$@).bin
	python3 tools/fwtool.py pack --bin $$(basename $$@).bin --version $(2).$(3).$(4) --slot $(5) -o $$@
endef

$(eval $(call APP_RULE,good,1,0,0,a,))
$(eval $(call APP_RULE,good,1,0,0,b,))
$(eval $(call APP_RULE,good,1,1,0,a,))
$(eval $(call APP_RULE,good,1,1,0,b,))
$(eval $(call APP_RULE,noconfirm,1,2,0,a,-DAPP_NOCONFIRM))
$(eval $(call APP_RULE,noconfirm,1,2,0,b,-DAPP_NOCONFIRM))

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
	python3 -m unittest discover -s tests/unit -p 'test_*.py'

qemu-test: all
	cd tests/qemu && python3 -m unittest discover -v -p 'test_*.py'

# Starts a blank device with its UART on TCP port 5555. Use tools/fwtool.py
# from another terminal; see README.md for a walkthrough. Ctrl-C stops it.
run: all
	@echo "UART on tcp:127.0.0.1:5555 - try:"
	@echo "  python3 tools/fwtool.py info --port tcp:127.0.0.1:5555"
	qemu-system-arm -M mps2-an385 -nographic -monitor none \
	    -serial tcp:127.0.0.1:5555,server=on,wait=off -kernel $(BUILD)/boot.elf

clean:
	rm -rf $(BUILD)
