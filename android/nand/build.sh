#!/bin/sh
# The flash tools, static, for the tablet's Linux: android/nand/build.sh OUTDIR
# (the port's cross-compiler container; `sg docker -c` where the session
# needs it).  All three are built against a copy of the port's ppn.c whose
# waits do not count time the process spent off the CPU (k93late.h says why);
# k93recover's copy also has 2 as the asynchronous power state, the value the
# kernel driver sends (the header's 1 is "low power", and no tool of the
# port's uses it).  The port's own files are not changed.
set -eu
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${1:?usage: build.sh OUTDIR}"
mkdir -p "$OUT"
docker run --rm --user "$(id -u):$(id -g)" -v "$ROOT":/src:ro -v "$OUT":/out cascadia-build bash -ec '
    CC="arm-linux-gnueabihf-gcc -static -O2 -Wall -D_FILE_OFFSET_BITS=64 -include /src/android/nand/k93late.h"
    N=/src/devices/a5/tools/nand
    T=$(mktemp -d)
    cp $N/ppn.c $N/ppn.h $T/
    sed -i "s/now_us() - t0 > \([0-9]*\)/k93_late(\&t0, \1)/" $T/ppn.c
    [ "$(grep -c "k93_late(&t0, " $T/ppn.c)" = 5 ] && ! grep -q "now_us() - t0" $T/ppn.c
    $CC -I $T -o /out/k93scan /src/android/nand/k93scan.c $T/ppn.c
    $CC -I $T -o /out/k93nand /src/android/nand/k93nand.c $T/ppn.c
    sed -i "s/^#define PPN_PS_ASYNC .*/#define PPN_PS_ASYNC            0x02/" $T/ppn.h
    grep -q "PPN_PS_ASYNC            0x02" $T/ppn.h
    $CC -I $T -o /out/k93recover /src/android/nand/k93recover.c $T/ppn.c
    # The iPhone 4S (N94): 2064 blocks a CAU, so 12 block bits (its device
    # parameters, 0x18 and 0x1c): the CAU sits at bit 20 of a row, not 19.
    mkdir -p /out/n94
    cp $N/ppn.h $T/ppn.h
    sed -i "s/(uint32_t)(cau) << 19)/(uint32_t)(cau) << 20)/" $T/ppn.h
    grep -q "(cau) << 20)" $T/ppn.h
    $CC -DNAND_BLOCKS=2064 -DNAND_T_USER=1 -DNAND_LBA_OFF=8 -I $T -o /out/n94/k93scan /src/android/nand/k93scan.c $T/ppn.c
    $CC -DNAND_BLOCKS=2064 -DNAND_T_USER=1 -DNAND_LBA_OFF=8 -DNAND_SECTOR_4K -I $T -o /out/n94/k93nand /src/android/nand/k93nand.c $T/ppn.c
    sed -i "s/^#define PPN_PS_ASYNC .*/#define PPN_PS_ASYNC            0x02/" $T/ppn.h
    $CC -DNAND_BLOCKS=2064 -I $T -o /out/n94/k93recover /src/android/nand/k93recover.c $T/ppn.c
    # and the launcher'"'"'s helper that mounts an image file without caching the file itself
    arm-linux-gnueabihf-gcc -static -O2 -Wall -o /out/slate-loop /src/android/target/slate-loop.c
    # and the sized loop for an HFS+ volume smaller than its partition (iPhone 4S)
    arm-linux-gnueabihf-gcc -static -O2 -Wall -o /out/slate-losize /src/android/target/slate-losize.c
    rm -rf $T
'
ls -la "$OUT"/k93scan "$OUT"/k93nand "$OUT"/k93recover "$OUT"/slate-loop
