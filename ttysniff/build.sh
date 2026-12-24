#!/bin/sh
# Build libttysniff.so for the Toon 2 (run in WSL/Linux with the Linaro
# armhf toolchain, same TC_ROOT as lvgl_ui_recovered/src/Makefile).
#   sh build.sh          Toon 2: libttysniff.so (shipped with every release)
#   sh build.sh toon1    Toon 1: libttysniff-toon1.so (Toon 1 toolchain, glibc 2.21 Toon; not in the
#                        release: given to a user by hand for a capture, e.g. of hdrv_zwave on
#                        /dev/ttymxc2, see docs/ENECO-INVENTORY.md 2026-12-07)
set -e
cd "$(dirname "$0")"
TC_ROOT=${TC_ROOT:-$HOME/toolchains}
if [ "${1:-}" = toon1 ]; then
    T=$TC_ROOT/toon1-toolchain
    CROSS=$T/bin/arm-linux-
    OUT=libttysniff-toon1.so
    ${CROSS}gcc --sysroot=$T/arm-buildroot-linux-gnueabi/sysroot -march=armv5te -marm -mfloat-abi=soft \
        -shared -fPIC -O2 -Wall -Wextra -o $OUT ttysniff.c -ldl
else
    T=$TC_ROOT/linaro
    CROSS=$T/bin/arm-linux-gnueabihf-
    OUT=libttysniff.so
    ${CROSS}gcc --sysroot=$T/arm-linux-gnueabihf/libc -shared -fPIC -O2 -Wall -Wextra \
        -o $OUT ttysniff.c -ldl
fi
${CROSS}strip $OUT
# Same rule as `make abi-check`: nothing newer than the Toon's glibc 2.21.
bad=$(${CROSS}readelf -V $OUT | grep -oE 'GLIBC_2\.[0-9]+' | sort -uV \
      | awk -F. '$2+0 > 21 {print}')
if [ -n "$bad" ]; then echo "FAIL: needs $bad"; exit 1; fi
echo "OK: $OUT $(wc -c < $OUT) bytes, glibc <= 2.21"
${CROSS}readelf --dyn-syms $OUT | awk '$7=="UND"{print $8}' | sort -u | tr '\n' ' '; echo
