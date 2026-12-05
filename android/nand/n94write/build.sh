#!/bin/sh
# build.sh OUTDIR -- n94write, static ARM, in the port's cross-compiler image.
set -eu
ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
OUT="${1:?usage: build.sh OUTDIR}"; mkdir -p "$OUT"
docker run --rm --user "$(id -u):$(id -g)" -v "$ROOT":/src:ro -v "$OUT":/out cascadia-build bash -ec '
    A=/src/devices/a5/patches/files/drivers/mtd/nand/apple
    T=$(mktemp -d)
    # apple_ppn.c: the hardware layer only (from after its includes to its module glue)
    end=$(grep -n "^struct apple_ppn \*apple_ppn_get" $A/apple_ppn.c | cut -d: -f1)
    start=$(grep -n "^#include \"sftl.h\"" $A/apple_ppn.c | cut -d: -f1)
    sed -n "$((start + 1)),$((end - 1))p" $A/apple_ppn.c | grep -v "^EXPORT_SYMBOL" > $T/apple_ppn_core.c
    cp /src/devices/a5/tools/nand/ppn.c /src/devices/a5/tools/nand/ppn.h $T/
    arm-linux-gnueabihf-gcc -O2 -Wall -Wno-unused-function -Wno-unused-variable -DSFTL_N94 \
        -include /src/android/nand/n94write/kshim.h -I$T -I$A -I/src/devices/a5/tools/nand-volume \
        -I/src/android/nand/n94write -c -o $T/main.o /src/android/nand/n94write/main.c
    arm-linux-gnueabihf-gcc -O2 -Wall -D_FILE_OFFSET_BITS=64 -include /src/android/nand/k93late.h -I$T \
        -c -o $T/ppn.o $T/ppn.c
    arm-linux-gnueabihf-gcc -static -o /out/n94write $T/main.o $T/ppn.o
    rm -rf $T
'
