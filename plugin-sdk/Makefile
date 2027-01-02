# An app's own tile for FreeToon, for both Toons and for the simulator. See README.md.
#   make APP=example-weather                 # toon2, toon1, sim and sim1
#   make APP=example-weather toon2           # only that one
#   make APP=example-weather package         # the .tgz for the Marktplaats
#   make APP=example-weather check           # do the two for the Toons load on a Toon?
# APP is a folder with manifest.json and one or more .c files; <id> comes from the manifest. The result: APP/out/<id>/,
# which is the folder that goes to /mnt/data/integrations/ on a Toon.
APP     ?= example-weather
TC_ROOT ?= $(HOME)/toolchains
SRC     := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))../lvgl_ui_recovered/src
ID      := $(shell sed -n 's/^.*"id"[ ]*:[ ]*"\([A-Za-z0-9_-]*\)".*$$/\1/p' $(APP)/manifest.json | head -1)
OUT     ?= $(APP)/out
DIR     := $(OUT)/$(ID)
CFILES  := $(wildcard $(APP)/*.c)
CFLAGS  := -O2 -Wall -Wextra -Wno-unused-parameter -fPIC -shared -fvisibility=hidden \
           -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE -I$(SRC) -I$(SRC)/lvgl $(SAN)
T2      := $(TC_ROOT)/linaro/bin/arm-linux-gnueabihf-
T1      := $(TC_ROOT)/toon1-toolchain/bin/arm-linux-

all: toon2 toon1 sim sim1
toon2: $(DIR)/$(ID)_tile.toon2.so
toon1: $(DIR)/$(ID)_tile.toon1.so
sim:   $(DIR)/$(ID)_tile.sim.so
sim1:  $(DIR)/$(ID)_tile.sim1.so

$(DIR)/manifest.json: $(APP)/manifest.json
	@test -n "$(ID)" || { echo "no id in $(APP)/manifest.json"; exit 1; }
	mkdir -p $(DIR) && cp $< $@
$(DIR)/$(ID)_tile.toon2.so: $(CFILES) $(SRC)/ft_tile_api.h $(DIR)/manifest.json
	$(T2)gcc --sysroot=$(TC_ROOT)/linaro/arm-linux-gnueabihf/libc $(CFLAGS) $(CFILES) -lm -o $@ && $(T2)strip $@
$(DIR)/$(ID)_tile.toon1.so: $(CFILES) $(SRC)/ft_tile_api.h $(DIR)/manifest.json
	$(T1)gcc --sysroot=$(TC_ROOT)/toon1-toolchain/arm-buildroot-linux-gnueabi/sysroot -march=armv5te -marm -mfloat-abi=soft \
	    -DTOON1 $(CFLAGS) $(CFILES) -lm -o $@ && $(T1)strip $@
$(DIR)/$(ID)_tile.sim.so: $(CFILES) $(SRC)/ft_tile_api.h $(DIR)/manifest.json
	gcc -g $(CFLAGS) $(CFILES) -lm -o $@
$(DIR)/$(ID)_tile.sim1.so: $(CFILES) $(SRC)/ft_tile_api.h $(DIR)/manifest.json
	gcc -g -DTOON1 $(CFLAGS) $(CFILES) -lm -o $@

# The package for the Marktplaats: the manifest and the libraries for the two Toons, owned by root.
package: check
	tar --owner=0 --group=0 --numeric-owner --mode=go-w -czf $(OUT)/$(ID).tgz -C $(DIR) manifest.json $(ID)_tile.toon1.so $(ID)_tile.toon2.so
	@echo "$(OUT)/$(ID).tgz:"; tar -tzvf $(OUT)/$(ID).tgz

# A Toon has glibc 2.21: a newer function in it, and the library does not load there.
# With TOONUI=<the toonui for that Toon>: does that have every LVGL function it uses?
check: check-toon2 check-toon1
check-toon2: toon2
check-toon1: toon1
check-toon2 check-toon1: check-%:
	@bad=0; for f in $(DIR)/$(ID)_tile.$*.so; do \
	  if [ -n "$(TOONUI)" ]; then for s in $$($(T2)readelf -W --dyn-syms $$f | awk '$$7 == "UND" && $$8 ~ /^_?lv_/ { print $$8 }'); do \
	    $(T2)readelf -W --dyn-syms $(TOONUI) | awk -v s=$$s '$$7 != "UND" && $$8 == s { f = 1 } END { exit !f }' || { bad=1; echo "$$f: not in FreeToon: $$s"; }; done; fi; \
	  v=$$($(T2)readelf -W --dyn-syms $$f | grep UND | grep -o 'GLIBC_2\.[0-9]*' | sort -u | awk -F. '$$2 > 21'); \
	  if [ -n "$$v" ]; then bad=1; echo "$$f needs a newer system than a Toon has:"; \
	    $(T2)readelf -W --dyn-syms $$f | grep UND | grep -E 'GLIBC_2\.(2[2-9]|[3-9][0-9])'; else echo "ok $$f"; fi; done; exit $$bad

clean:
	rm -rf $(OUT)
.PHONY: package all toon1 toon2 sim sim1 check check-toon1 check-toon2 clean
