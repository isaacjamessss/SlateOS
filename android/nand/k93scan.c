/* k93scan -- READ-ONLY survey of the iPad 2's PPN flash, for the standalone
 * storage investigation (STORAGE_ARCHITECTURE.md).
 *
 * Built on the port's devices/a5/tools/nand/ppn.c, unchanged: every command
 * byte goes through its read-only list, and nothing here can program or
 * erase.  The port's own readers (nandctl dump, iosnand) have the iPad
 * mini's geometry built in -- 16 KiB pages, 1064 blocks a CAU, four metadata
 * records a page -- and must not be pointed at this flash; this one refuses
 * to run unless the chips' own device parameters are the ones read from this
 * iPad on 2026-12-03: 2 CAUs, 2048 blocks a CAU, 256 pages a block, 8224
 * bytes a page.
 *
 *   k93scan meta [FIRST N]   for every die, blocks FIRST..FIRST+N-1 (default
 *                            all): the first 1040 bytes of each page are
 *                            read and one 24-byte record goes to stdout:
 *                              u8 die (bus | cau << 1), u8 status,
 *                              u16 block, u8 page, 3 zero, 16 bytes metadata
 *                            A block's pages stop at the first erased one.
 *   k93scan read DIE BLOCK PAGE   one whole page (8224 bytes) to stdout
 *   k93scan pages            stdin: 8-byte records, u32 where
 *                            ((die * BLOCKS + block) * 256 + page, or ffffffff;
 *                            BLOCKS 2048 on the iPad 2, 2064 on the 4S)
 *                            and u32 the logical block expected there;
 *                            stdout: the 8192 data bytes of each (the page
 *                            without its metadata), zeros for ffffffff, for
 *                            a page that does not read clean, and for one
 *                            whose metadata names another logical block.
 *                            Each such case is counted and said on stderr.
 *   k93scan raw              stdin: u32 where, as above; stdout: a status
 *                            byte and the whole 8224-byte page of each
 *
 * Progress and anything unexpected go to stderr.
 *
 * A page read is several commands; a package left in the middle of one
 * answers everything after it with a general error (0x51 / 0x55) until both
 * are reset (k93recover).  So TERM, INT, HUP and PIPE only set a flag that is
 * looked at between pages.  Never kill -9 this, and wait for it to end.
 */
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "ppn.h"

/* blocks a CAU: 2048 on the iPad 2, 2064 on the iPhone 4S (build.sh builds both) */
#ifndef NAND_BLOCKS
#define NAND_BLOCKS     2048
#endif
#define K93_BLOCKS      NAND_BLOCKS
/* the user-data record: type 0 / logical block at 12 (iPad 2, iOS 9);
 * type 1 / at 8 (iPhone 4S, iOS 6) -- k93nand.c says more */
#ifndef NAND_T_USER
#define NAND_T_USER     0x00
#endif
#ifndef NAND_LBA_OFF
#define NAND_LBA_OFF    12
#endif
#define K93_PAGES       256
#define K93_PAGE_RAW    8224
#define K93_META_OFF    1024
#define K93_META_READ   (K93_META_OFF + 16)

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static int geometry_ok(int bus)
{
    uint8_t buf[0x200] = { 0 }, st = 0;
    if (ppn_params(bus, 0, buf, &st) || st != 0x40 || memcmp(buf, "PPN Device Info", 15)) {
        fprintf(stderr, "k93scan: FMI%d: no device parameters (status 0x%02x)\n", bus, st);
        return 0;
    }
    uint32_t caus = le32(buf + 0x10), blocks = le32(buf + 0x18), pages = le32(buf + 0x20), page = le32(buf + 0x34);
    if (caus != 2 || blocks != K93_BLOCKS || pages != K93_PAGES || page != K93_PAGE_RAW) {
        fprintf(stderr, "k93scan: FMI%d: %u CAUs, %u blocks, %u pages of %u bytes: not the flash this was "
                "written for; nothing read\n", bus, caus, blocks, pages, page);
        return 0;
    }
    return 1;
}

static volatile sig_atomic_t stop;
static void on_signal(int s) { (void)s; stop = 1; }

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* the row bit that asks for the SLC view of a page (raw: where | 1 << 31);
 * K93SCAN_SLC_BIT=n sets it (the mini's driver uses 23) */
static uint32_t slc_row;

/* a failed read is read again; never ppn_recover() (k93late.h) */
static int read_page(unsigned die, unsigned blk, unsigned pg, uint8_t *buf, uint32_t len, uint8_t *st)
{
    int r = -1;
    for (int i = 0; i < K93_READ_TRIES && r; i++) {
        r = ppn_read_page(die & 1, 0, PPN_ROW(die >> 1, blk, pg) | slc_row, buf, len, st);
        if (r)
            fprintf(stderr, "k93scan: die %u block %u page %u: read failed (try %d)\n", die, blk, pg, i + 1);
    }
    return r;
}

int main(int argc, char **argv)
{
    static uint8_t buf[K93_PAGE_RAW + 32] __attribute__((aligned(4)));
    uint8_t st;

    if (argc < 2 || (strcmp(argv[1], "meta") && strcmp(argv[1], "read") && strcmp(argv[1], "pages")
                     && strcmp(argv[1], "raw"))) {
        fprintf(stderr, "usage: k93scan meta [FIRST N] | read DIE BLOCK PAGE | pages | raw\n");
        return 2;
    }
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    signal(SIGHUP, on_signal);
    signal(SIGPIPE, on_signal);
    ppn_open();
    for (int bus = 0; bus < PPN_BUSES; bus++)
        if (!ppn_claim(bus) || !geometry_ok(bus))
            return 1;

    if (!strcmp(argv[1], "read")) {
        if (argc < 5)
            return 2;
        unsigned die = atoi(argv[2]) & 3, blk = atoi(argv[3]), pg = atoi(argv[4]);
        if (blk >= K93_BLOCKS || pg >= K93_PAGES)
            return 2;
        int r = read_page(die, blk, pg, buf, K93_PAGE_RAW, &st);
        fprintf(stderr, "die %u block %u page %u: status 0x%02x%s\n", die, blk, pg, st, r ? " (failed)" : "");
        if (!r)
            fwrite(buf, 1, K93_PAGE_RAW, stdout);
        return r ? 1 : 0;
    }

    if (!strcmp(argv[1], "raw")) {
        uint8_t in[4];
        unsigned long n = 0, rawfails = 0;
        while (!stop && fread(in, 1, 4, stdin) == 4) {
            uint32_t where = le32(in);
            const char *sb = getenv("K93SCAN_SLC_BIT");
            int slc = where >> 31;
            if (slc && !sb) {
                fprintf(stderr, "k93scan: SLC asked for without K93SCAN_SLC_BIT\n");
                return 2;
            }
            slc_row = slc ? 1u << atoi(sb) : 0;
            where &= 0x7fffffffu;
            if (where >= 4u * K93_BLOCKS * K93_PAGES) {
                fprintf(stderr, "k93scan: position %u is past the flash\n", where);
                return 2;
            }
            unsigned die = where / (K93_BLOCKS * K93_PAGES), blk = where / K93_PAGES % K93_BLOCKS, pg = where % K93_PAGES;
            memset(buf, 0, K93_PAGE_RAW);
            if (read_page(die, blk, pg, buf, K93_PAGE_RAW, &st)) {
                st = 0xfe;
                if (++rawfails > 20) {
                    fprintf(stderr, "k93scan: too many bus failures; stopping after %lu pages\n", n);
                    fflush(stdout);
                    return 1;
                }
            }
            fwrite(&st, 1, 1, stdout);
            fwrite(buf, 1, K93_PAGE_RAW, stdout);
            n++;
        }
        fflush(stdout);
        fprintf(stderr, "k93scan: %lu pages\n", n);
        return 0;
    }

    if (!strcmp(argv[1], "pages")) {
        static uint8_t out[8192];
        uint8_t in[8];
        unsigned long n = 0, holes = 0, bad = 0, wrong = 0;
        double t0 = now();
        while (!stop && fread(in, 1, 8, stdin) == 8) {
            uint32_t where = le32(in), lba = le32(in + 4);
            memset(out, 0, sizeof(out));
            if (where == 0xffffffff) {
                holes++;
            } else {
                unsigned die = where / (K93_BLOCKS * K93_PAGES), blk = where / K93_PAGES % K93_BLOCKS, pg = where % K93_PAGES;
                int r = where >> 21 ? -1
                      : read_page(die, blk, pg, buf, K93_PAGE_RAW, &st);
                if (r || st != 0x40) {
                    if (bad++ < 50)
                        fprintf(stderr, "logical block %u at %u/%u/%u: %s, status 0x%02x\n", lba, die, blk, pg,
                                r ? "bus failure" : "not clean", st);
                } else if (buf[K93_META_OFF] != NAND_T_USER || le32(buf + K93_META_OFF + NAND_LBA_OFF) != lba) {
                    if (wrong++ < 50)
                        fprintf(stderr, "logical block %u at %u/%u/%u: the page says type %u, block %u\n", lba, die,
                                blk, pg, buf[K93_META_OFF], le32(buf + K93_META_OFF + NAND_LBA_OFF));
                } else {
                    memcpy(out, buf, K93_META_OFF);
                    memcpy(out + K93_META_OFF, buf + K93_META_OFF + 16, 8192 - K93_META_OFF);
                }
            }
            if (fwrite(out, 1, sizeof(out), stdout) != sizeof(out))
                return 1;
            if (++n % 32768 == 0)
                fprintf(stderr, "%lu pages in %.0f s\n", n, now() - t0);
        }
        fflush(stdout);
        fprintf(stderr, "k93scan: %lu logical blocks: %lu without a page, %lu unreadable, %lu not the block expected; "
                "%.0f s\n", n, holes, bad, wrong, now() - t0);
        return bad || wrong ? 1 : 0;
    }

    unsigned first = argc > 3 ? strtoul(argv[2], NULL, 0) : 0;
    unsigned n = argc > 3 ? strtoul(argv[3], NULL, 0) : K93_BLOCKS;
    if (first >= K93_BLOCKS || first + n > K93_BLOCKS)
        return 2;
    double t0 = now();
    unsigned long npages = 0, fails = 0;
    for (unsigned die = 0; die < 4; die++) {
        for (unsigned blk = first; blk < first + n; blk++) {
            for (unsigned pg = 0; pg < K93_PAGES; pg++) {
                if (stop) {
                    fflush(stdout);
                    fprintf(stderr, "k93scan: stopped by a signal at die %u block %u\n", die, blk);
                    return 1;
                }
                uint8_t rec[24] = { die, 0, blk & 0xff, blk >> 8, pg };
                int r = read_page(die, blk, pg, buf, K93_META_READ, &st);
                if (r) {
                    if (++fails > 20) {
                        fprintf(stderr, "k93scan: too many bus failures; stopping\n");
                        return 1;
                    }
                    st = 0xfe;
                }
                rec[1] = st;
                memcpy(rec + 8, buf + K93_META_OFF, 16);
                fwrite(rec, 1, sizeof(rec), stdout);
                npages++;
                if (st == PPN_ST_ERASED)
                    break;
            }
            if (blk % 128 == 127)
                fprintf(stderr, "die %u block %u: %lu pages in %.0f s\n", die, blk, npages, now() - t0);
        }
        fflush(stdout);
    }
    fprintf(stderr, "k93scan: %lu pages, %lu bus failures, %.0f s\n", npages, fails, now() - t0);
    return 0;
}
