/* k93recover -- bring the iPad 2's two PPN packages back after a general
 * error (every command answering 0x51 / 0x55).
 *
 * How it gets there: a reader killed in the middle of a page read (seen
 * 2026-12-03), or two command streams on one bus.  The flash's contents are
 * not involved: this is the package's interface state, and a reboot through
 * iOS clears it too.
 *
 * The sequence is the port's own bring-up (devices/a5/docs/research/
 * p105-nand-spec.md 1.3, and apple_ppn.c, which runs it at every probe):
 *
 *   1. both buses on their slowest timing (IF_CTRL 0xffff);
 *   2. NAND reset, FFh, on both, and 50 ms;
 *   3. READ ID must say PPN, the device parameters must be this iPad's;
 *   4. power state, on both, only now: set-feature 0x180 = 2
 *      (asynchronous).  A reset leaves a package in low power (1), where a
 *      page read fails with a general error -- and a reset of one package
 *      puts the OTHER back in low power as well (seen 2026-12-03: bus 0
 *      brought up, then bus 1 reset, and bus 0's next page read failed).
 *      Hence both, always, and in this order;
 *   5. the timing the boot chain left on this iPad (IF_CTRL 0x22020, from
 *      `nandctl regs` before anything had gone wrong);
 *   6. one page read on each as a test.
 *
 * Nothing here programs or erases.  The one setter is the port's
 * ppn_set_power_state; it is built here with its asynchronous value as 2
 * (android/nand/build.sh), which is what the kernel driver sends.
 */
/* blocks a CAU: 2048 on the iPad 2, 2064 on the iPhone 4S (build.sh builds both) */
#ifndef NAND_BLOCKS
#define NAND_BLOCKS     2048
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ppn.h"

#define K93_IF_CTRL     0x22020u

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

int main(int argc, char **argv)
{
    static uint8_t buf[8224 + 32] __attribute__((aligned(4)));
    uint8_t id[8], st, ps[4];
    int r, bad = 0;

    (void)argv;
    if (argc != 1) {
        fprintf(stderr, "usage: k93recover   (both buses, always)\n");
        return 2;
    }
    if (PPN_PS_ASYNC != 2) {
        fprintf(stderr, "k93recover: built without the asynchronous power state as 2\n");
        return 2;
    }
    ppn_open();
    for (int bus = 0; bus < PPN_BUSES; bus++)
        if (!ppn_gates_on(bus) || !ppn_lock(bus))
            return 1;

    for (int bus = 0; bus < PPN_BUSES; bus++) {
        PPN_W(ppn_fmc[bus], FMC_ON, 1);
        PPN_W(ppn_fmc[bus], FMC_IF_CTRL, 0xffff);
    }
    for (int bus = 0; bus < PPN_BUSES; bus++) {
        r = ppn_nand_reset(bus, 0);
        printf("FMI%d: reset %s\n", bus, r ? "timed out" : "ok");
        if (r)
            return 1;
    }
    usleep(50000);
    for (int bus = 0; bus < PPN_BUSES; bus++) {
        PPN_W(ppn_fmc[bus], FMC_IF_CTRL, 0xffff);
        memset(id, 0, sizeof(id));
        if (ppn_read_id(bus, 0, 0, id) || memcmp(id, "PPN", 3)) {
            printf("FMI%d: READ ID %02x %02x %02x %02x: not PPN; stopping\n", bus, id[0], id[1], id[2], id[3]);
            return 1;
        }
        st = 0;
        if (ppn_params(bus, 0, buf, &st) || st != 0x40 || memcmp(buf, "PPN Device Info", 15)
            || le32(buf + 0x10) != 2 || le32(buf + 0x18) != NAND_BLOCKS || le32(buf + 0x20) != 256
            || le32(buf + 0x34) != 8224) {
            printf("FMI%d: device parameters: status 0x%02x, or not this iPad's flash; stopping\n", bus, st);
            return 1;
        }
        memset(ps, 0, sizeof(ps));
        ppn_get_feature(bus, 0, PPN_FEATURE_POWER_STATE, ps, 4, &st);
        printf("FMI%d: PPN, parameters as expected; power state %u (status 0x%02x)\n", bus, ps[0], st);
    }
    for (int bus = 0; bus < PPN_BUSES; bus++) {
        r = ppn_set_power_state(bus, 0, PPN_PS_ASYNC, &st);
        printf("FMI%d: power state -> 2: status 0x%02x%s\n", bus, st, r ? " (failed)" : "");
        if (r)
            return 1;
    }
    for (int bus = 0; bus < PPN_BUSES; bus++)
        PPN_W(ppn_fmc[bus], FMC_IF_CTRL, K93_IF_CTRL);
    for (int bus = 0; bus < PPN_BUSES; bus++) {
        memset(ps, 0, sizeof(ps));
        ppn_get_feature(bus, 0, PPN_FEATURE_POWER_STATE, ps, 4, &st);
        printf("FMI%d: power state now %u (status 0x%02x)\n", bus, ps[0], st);
    }
    for (int bus = 0; bus < PPN_BUSES; bus++) {
        r = ppn_read_page(bus, 0, PPN_ROW(0, 100, 0), buf, 8224, &st);
        printf("FMI%d: block 100 page 0: status 0x%02x%s; record", bus, st, r ? " (bus failure)" : "");
        for (int i = 0; i < 16; i++)
            printf(" %02x", buf[1024 + i]);
        printf("\n");
        bad |= r || st != 0x40;
    }
    return bad;
}
