CROSS ?= arm-none-eabi-
CC := $(CROSS)gcc
PYTHON ?= python3
CURL ?= curl
LIBOPENCM3_REF := a3977e14519e4cff8d1feb96445655465797908b
LIBOPENCM3 ?= $(CURDIR)/build/deps/libopencm3-$(LIBOPENCM3_REF)
LIBRARY := $(LIBOPENCM3)/lib/libopencm3_stm32f0.a
CFLAGS := -mcpu=cortex-m0 -mthumb -Os -ffreestanding -fno-unwind-tables \
          -fno-asynchronous-unwind-tables -Wall -Wextra -Werror
LDFLAGS := -nostdlib -Wl,--build-id=none -T probe.ld
AMR := ../../lib/amr14095
DRIVER := $(AMR)/driver.c
CORE := $(DRIVER) $(AMR)/gesture.c $(AMR)/settings.c
CORE_HEADERS := $(CORE:.c=.h)

.PHONY: probe hid deps
probe: build/probe.elf
hid: build/amr14095-hid.elf
deps: $(LIBRARY)

$(LIBRARY):
	mkdir -p build/deps
	test -d "$(LIBOPENCM3)" || { $(CURL) -fsSL https://codeload.github.com/libopencm3/libopencm3/tar.gz/$(LIBOPENCM3_REF) -o build/deps/libopencm3.tar.gz && tar -xzf build/deps/libopencm3.tar.gz -C build/deps; }
	$(MAKE) -C "$(LIBOPENCM3)" PREFIX="$(CROSS)" TARGETS=stm32/f0

build/calibration.h: ../../calibration/amr14095-buttons.json ../../scripts/gen_calibration.py \
                     ../../scripts/button_calibration.py ../../scripts/touch_calibration.py
	mkdir -p build
	$(PYTHON) ../../scripts/gen_calibration.py $< > $@.tmp
	mv $@.tmp $@

build/probe.elf: probe.c probe.ld $(DRIVER) $(AMR)/driver.h Makefile
	mkdir -p build
	$(CC) $(CFLAGS) $(LDFLAGS) -I$(AMR) probe.c $(DRIVER) -lgcc -o $@

HID_SOURCES := hid/settings_store.c hid/usb_config.c hid/usb_mouse.c
HID_HEADERS := $(HID_SOURCES:.c=.h)

build/amr14095-hid.elf: probe.c probe.ld $(CORE) $(CORE_HEADERS) $(HID_SOURCES) $(HID_HEADERS) \
                       build/calibration.h $(LIBRARY) Makefile
	$(CC) $(CFLAGS) $(LDFLAGS) -DAMR_USB_HID -DSTM32F0 -Ibuild -I$(AMR) -I"$(LIBOPENCM3)/include" \
		probe.c $(CORE) $(HID_SOURCES) "$(LIBRARY)" -lc -lgcc -o $@
