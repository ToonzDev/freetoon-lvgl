# freetoon_zwave: FreeToon's own Z-Wave Serial API driver (see main.c).
#   make TARGET=toon1    Toon 1 (ARM926, soft-float)  -> build/toon1/freetoon_zwave-toon1
#   make TARGET=toon2    Toon 2 (Cortex-A9, armhf)    -> build/toon2/freetoon_zwave
#   make TARGET=host     PC, with the self-test       -> build/host/freetoon_zwave-host
#   make TARGET=host test
# Toolchains as in lvgl_ui_recovered/src/Makefile (TC_ROOT, default ~/toolchains).
TC_ROOT ?= $(HOME)/toolchains
TARGET  ?= toon2

SRCS := main.c zwave_serial.c zwave_proto.c zwave_bxt.c zwave_store.c zwave_api.c zwave_import.c zwave_ma.c
HDRS := zwave_serial.h zwave_proto.h zwave_bxt.h zwave_store.h zwave_api.h zwave_import.h zwave_ma.h

ifeq ($(TARGET),toon2)
  CROSS := $(TC_ROOT)/linaro/bin/arm-linux-gnueabihf-
  FLAGS := --sysroot=$(TC_ROOT)/linaro/arm-linux-gnueabihf/libc
  OUT   := build/toon2/freetoon_zwave
  LIBS  :=
  POST  := $(CROSS)strip $(OUT)
else ifeq ($(TARGET),toon1)
  CROSS := $(TC_ROOT)/toon1-toolchain/bin/arm-linux-
  FLAGS := --sysroot=$(TC_ROOT)/toon1-toolchain/arm-buildroot-linux-gnueabi/sysroot \
           -march=armv5te -marm -mfloat-abi=soft -DTOON1
  OUT   := build/toon1/freetoon_zwave-toon1
  LIBS  :=
  # the buildroot toolchain stamps an ABI note "Linux 4.1.0"; the Toon 1's
  # ld-2.21 refuses that on its 2.6.36 kernel ("FATAL: kernel too old")
  POST  := $(CROSS)objcopy --remove-section .note.ABI-tag $(OUT) && $(CROSS)strip $(OUT)
else
  CROSS :=
  FLAGS := -DZW_BENCH -g
  OUT   := build/host/freetoon_zwave-host
  SRCS  += bench.c
  LIBS  := -lutil -lm
  POST  := true
endif

CFLAGS  := $(FLAGS) -O2 -Wall -Wextra
LDLIBS  := -lpthread $(LIBS)

$(OUT): $(SRCS) $(HDRS) Makefile
	@mkdir -p $(dir $(OUT))
	$(CROSS)gcc $(CFLAGS) -o $@ $(SRCS) $(LDLIBS)
	$(POST)
ifneq ($(TARGET),host)
	@$(MAKE) --no-print-directory abi-check TARGET=$(TARGET)
endif

# Same rule as the main project: nothing newer than the Toons' glibc 2.21,
# and (Toon 1) no ABI note left.
abi-check: $(OUT)
	@bad=$$($(CROSS)readelf -V $(OUT) | grep -oE 'GLIBC_2\.[0-9]+' | sort -uV | awk -F. '$$2+0 > 21'); \
	if [ -n "$$bad" ]; then echo "ABI FAIL: $(OUT) needs $$bad"; exit 1; fi; \
	if $(CROSS)readelf -n $(OUT) | grep -q NT_GNU_ABI_TAG && [ "$(TARGET)" = toon1 ]; then \
	  echo "ABI FAIL: $(OUT) still has an ABI note"; exit 1; fi; \
	echo "ABI OK: $(OUT) needs at most $$($(CROSS)readelf -V $(OUT) | grep -oE 'GLIBC_2\.[0-9]+' | sort -uV | tail -n 1)"

test: $(OUT)
	./$(OUT) --bench

clean:
	rm -rf build

.PHONY: abi-check test clean
