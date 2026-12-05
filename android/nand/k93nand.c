/* k93nand -- iOS's partitions on the iPad 2's flash as READ-ONLY block
 * devices, for the standalone-storage work (STORAGE_ARCHITECTURE.md, 9).
 *
 *   NAND -> PPN pages (the port's ppn.c, unchanged: no program, no erase)
 *        -> the map of logical blocks -> disk0 -> LwVM -> NBD
 *
 * What the port's iosnand does for the iPad mini, for this iPad's flash
 * (2 CAUs x 2048 blocks x 256 pages of 8 KiB a package; one 16-byte record a
 * page; a logical block is one page), and with a mount that takes seconds:
 * the map comes from the tables of contents iOS's translation layer writes
 * as the last page of every full block group, not from every page.
 *
 *   k93nand parts                   iOS's partitions
 *   k93nand map                     the map to stdout: u32 a logical block,
 *                                   (die * 2048 + block) * 256 + page
 *   k93nand read LBA [N]            logical blocks (8 KiB each) to stdout
 *   k93nand serve [-n FIRST] [PARTITION...]
 *                                   /dev/nbdFIRST.. (default 4), read-only,
 *                                   until killed; default partition: System
 *
 * A die here is bus | cau << 1: the order iOS writes them in.  A block
 * group is one block number on the four dies; pages are written across the
 * dies, then down the pages.  Every page read through the map is checked
 * against its own record (user data, and the logical block asked for), so a
 * wrong map gives an I/O error, not wrong data.
 *
 * A page read is several commands; a package left in the middle of one
 * answers everything after it with a general error (0x51 / 0x55) until both
 * are reset (k93recover).  So TERM, INT and HUP only set a flag that is
 * looked at between pages.  Never kill -9 this; stop it with TERM and wait.
 */
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <linux/nbd.h>

#include "ppn.h"

/* blocks a CAU: 2048 on the iPad 2, 2064 on the iPhone 4S (build.sh builds both) */
#ifndef NAND_BLOCKS
#define NAND_BLOCKS     2048
#endif
#define BLOCKS          NAND_BLOCKS
#define PAGES           256
#define PAGE_RAW        8224
#define META_OFF        1024
#define META_READ       (META_OFF + 16)
/*
 * The logical unit.  iOS 9 on the iPad 2: one 8 KiB logical block a page.
 * iOS 6.1.3 on the iPhone 4S (NAND_SECTOR_4K): a 4 KiB sector, two to a
 * page, each with its own record: a page is two 4112-byte halves, each
 * [1024 data][16-byte record][3072 data] (record 0 at 1024, record 1 at
 * 5136).  The two sectors of a page need not be neighbours (one page held
 * 6177 and 4131).  The map holds where << 1 | half.  (2026-12-04, found
 * when HFS refused an extents node taken as "L + 1".)
 */
#define SECT_RAW        4112
#ifdef NAND_SECTOR_4K
#define LBA_SIZE        4096
#define MAX_LBA         (1u << 22)
#else
#define LBA_SIZE        8192
#define MAX_LBA         (1u << 21)
#endif
#define NOWHERE         0xffffffffu
/* A page's 16-byte record: type, pad, 48-bit write sequence, then two
 * 32-bit fields.  iOS 9.3.5 on the iPad 2: user data is type 0 and the
 * logical block is at 12.  iOS 6.1.3 on the iPhone 4S (and iOS 8 on the
 * mini): type 1, logical block at 8, the stamp at 12 (k93scan, 2026-12-04). */
#ifndef NAND_T_USER
#define NAND_T_USER     0x00
#endif
#ifndef NAND_LBA_OFF
#define NAND_LBA_OFF    12
#endif
#define T_USER          NAND_T_USER
#define T_TOC           0x1c
#define TOC_ENTRIES     (4 * PAGES - 1)
#define LWVM_CHUNK_LBAS ((16u << 20) / LBA_SIZE)  /* 16 MiB */
#define LWVM_HDR        0xf000
#define LWVM_FREE       0xf3ff

#define WHERE(die, blk, pg)     ((((uint32_t)(die) * BLOCKS + (blk)) * PAGES) + (pg))

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t meta_seq(const uint8_t *m)
{
    uint64_t s = 0;
    for (int i = 5; i >= 0; i--)
        s = s << 8 | m[2 + i];
    return s;
}

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* ---- pages --------------------------------------------------------------- */

static volatile sig_atomic_t stop;
static void on_signal(int s) { (void)s; stop = 1; }

static unsigned long nreads, nfails, ngeneral;

/* the first len bytes of a page; the status byte, or 0xfe for a bus failure */
static uint8_t page(uint32_t where, uint8_t *buf, uint32_t len)
{
    unsigned die = where / (BLOCKS * PAGES), blk = where / PAGES % BLOCKS, pg = where % PAGES;
    uint8_t st = 0;
    nreads++;
    int tries = 0;
    /* a failed read is read again; never ppn_recover() (k93late.h) */
    while (ppn_read_page(die & 1, 0, PPN_ROW(die >> 1, blk, pg), buf, len, &st)) {
        nfails++;
        if (++tries >= K93_READ_TRIES)
            return 0xfe;
    }
    if (st & 0x10)
        ngeneral++;
    return st;
}

static int geometry_ok(int bus)
{
    uint8_t buf[0x200] = { 0 }, st = 0;
    if (ppn_params(bus, 0, buf, &st) || st != 0x40 || memcmp(buf, "PPN Device Info", 15)) {
        fprintf(stderr, "k93nand: FMI%d: no device parameters (status 0x%02x)\n", bus, st);
        return 0;
    }
    uint32_t caus = le32(buf + 0x10), blocks = le32(buf + 0x18), pages = le32(buf + 0x20), size = le32(buf + 0x34);
    if (caus != 2 || blocks != BLOCKS || pages != PAGES || size != PAGE_RAW) {
        fprintf(stderr, "k93nand: FMI%d: %u CAUs, %u blocks, %u pages of %u bytes: not the flash this was "
                "written for; nothing read\n", bus, caus, blocks, pages, size);
        return 0;
    }
    return 1;
}

/* ---- the map ------------------------------------------------------------- */

static uint32_t *l2p;                       /* logical block -> where */
static struct group {
    uint8_t kind;                           /* 0 nothing, 1 has a table, 2 read page by page */
    uint64_t first, last;                   /* sequence of its first and last user page */
} groups[BLOCKS];
static struct loose { uint64_t seq; uint32_t where, lba; } *loose;
static unsigned long nloose, loose_cap, nsettled;

static int by_first(const void *a, const void *b)
{
    const struct group *x = &groups[*(const uint16_t *)a], *y = &groups[*(const uint16_t *)b];
    return x->first < y->first ? -1 : x->first > y->first;
}

static int by_seq(const void *a, const void *b)
{
    const struct loose *x = a, *y = b;
    return x->seq < y->seq ? -1 : x->seq > y->seq;
}

/* the write sequence of a user page, from its own record; 0 if it is not one */
static uint64_t seq_of(uint32_t where)
{
    static uint8_t b[META_READ + 16];
    uint8_t st = page(where, b, META_READ);
    nsettled++;
    return PPN_ST_OK(st) && b[META_OFF] == T_USER ? meta_seq(b + META_OFF) : 0;
}

static int add_loose(uint64_t seq, uint32_t where, uint32_t lba)
{
    if (nloose == loose_cap) {
        loose_cap = loose_cap ? loose_cap * 2 : 4096;
        loose = realloc(loose, loose_cap * sizeof(*loose));
        if (!loose)
            return -1;
    }
    loose[nloose++] = (struct loose){ seq, where, lba };
    return 0;
}

static int mount_map(void)
{
    static uint8_t buf[PAGE_RAW + 32] __attribute__((aligned(4)));
    static uint8_t first_st[4][BLOCKS], first_type[4][BLOCKS];
    static uint32_t first_lba[4][BLOCKS];
    static uint64_t first_seq[4][BLOCKS];
    static uint32_t (*tocs)[TOC_ENTRIES];
    static uint16_t order[BLOCKS];
    unsigned ntoc = 0, nscan = 0;
    double t0 = now();

    l2p = malloc(MAX_LBA * sizeof(*l2p));
    tocs = malloc(sizeof(*tocs) * BLOCKS);
    if (!l2p || !tocs)
        return -1;
    memset(l2p, 0xff, MAX_LBA * sizeof(*l2p));

    /* 1. the first page of every block: what kind of block it is */
    for (unsigned die = 0; die < 4; die++)
        for (unsigned blk = 0; blk < BLOCKS; blk++) {
            uint8_t st = page(WHERE(die, blk, 0), buf, META_READ);
            first_st[die][blk] = st;
            first_type[die][blk] = buf[META_OFF];
            first_seq[die][blk] = meta_seq(buf + META_OFF);
            first_lba[die][blk] = le32(buf + META_OFF + NAND_LBA_OFF);
            if (stop)
                return -1;
        }
    if (ngeneral) {
        fprintf(stderr, "k93nand: %lu of %lu first pages answered with a general error: the packages need "
                "k93recover (or a reboot through iOS); nothing more read\n", ngeneral, nreads);
        return -1;
    }

    /* 2. block groups: a table of contents where there is one that agrees
     *    with the first pages, else every page's own record */
    for (unsigned blk = 0; blk < BLOCKS; blk++) {
        struct group *g = &groups[blk];
        int user[4], all = 1, any = 0;
        if (stop)
            return -1;
        for (unsigned die = 0; die < 4; die++) {
            user[die] = PPN_ST_OK(first_st[die][blk]) && first_type[die][blk] == T_USER
                        && first_lba[die][blk] < MAX_LBA;
            all &= user[die];
            any |= user[die];
        }
        if (!any)
            continue;
#ifdef NAND_SECTOR_4K
        /*
         * iOS 6's table of contents (die 3's last page, type 0x1c): runs of
         * 16 bytes -- first sector index in the group, a stamp, the first
         * logical sector, a count -- over the group's 2046 data sectors in
         * write order (die 0..3 across, two sectors a page, then down).  A
         * group is written in one go: sector i's sequence is the first
         * page's plus i.  Anything that does not add up: read page by page.
         * K93NAND_NOTOC=1 forces that (to check the tables against it).
         */
        if (all && !getenv("K93NAND_NOTOC")) {
            uint8_t st = page(WHERE(3, blk, PAGES - 1), buf, PAGE_RAW);
            if (PPN_ST_OK(st) && buf[META_OFF] == T_TOC) {
                static uint8_t d[2 * LBA_SIZE];
                for (unsigned h = 0; h < 2; h++) {
                    memcpy(d + h * LBA_SIZE, buf + h * SECT_RAW, META_OFF);
                    memcpy(d + h * LBA_SIZE + META_OFF, buf + h * SECT_RAW + META_OFF + 16, LBA_SIZE - META_OFF);
                }
                const unsigned total = 4 * PAGES * 2 - 2;
                unsigned covered = 0, ok = 1;
                unsigned long mark = nloose;
                for (unsigned o = 0; o + 16 <= sizeof(d) && covered < total; o += 16) {
                    uint32_t idx = le32(d + o), lba = le32(d + o + 8), cnt = le32(d + o + 12);
                    if (idx != covered || !cnt || idx + cnt > total || lba + cnt > MAX_LBA) {
                        ok = 0;
                        break;
                    }
                    for (uint32_t k = 0; k < cnt && ok; k++) {
                        uint32_t i = idx + k;
                        uint32_t w = WHERE((i >> 1) & 3, blk, i >> 3) << 1 | (i & 1);
                        if (add_loose(first_seq[0][blk] + i, w, lba + k))
                            return -1;
                    }
                    covered += cnt;
                }
                ok &= covered == total && le32(d + 8) == first_lba[0][blk];
                if (ok) {
                    g->kind = 1;
                    ntoc++;
                    continue;
                }
                nloose = mark;              /* drop what this table added */
            }
        }
        all = 0;
#endif
        if (all) {
            uint8_t st = page(WHERE(3, blk, PAGES - 1), buf, PAGE_RAW);
            if (PPN_ST_OK(st) && buf[META_OFF] == T_TOC) {
                uint32_t *toc = tocs[blk];
                for (unsigned i = 0; i < TOC_ENTRIES; i++) {
                    unsigned o = i * 4;
                    toc[i] = le32(buf + (o < META_OFF ? o : o + 16));
                }
                int agrees = 1;
                for (unsigned die = 0; die < 4; die++)
                    agrees &= toc[die] == first_lba[die][blk];
                /* the last entry: die 2's last page (die 3's is the table) */
                st = page(WHERE(2, blk, PAGES - 1), buf, META_READ);
                if (agrees && PPN_ST_OK(st) && buf[META_OFF] == T_USER
                    && le32(buf + META_OFF + NAND_LBA_OFF) == toc[TOC_ENTRIES - 1]) {
                    g->kind = 1;
                    g->first = first_seq[0][blk];
                    g->last = meta_seq(buf + META_OFF);
                    order[ntoc++] = blk;
                    continue;
                }
            }
        }
        g->kind = 2;
        g->first = ~0ull;
        nscan++;
        for (unsigned die = 0; die < 4; die++) {
            if (!user[die])
                continue;
            for (unsigned pg = 0; pg < PAGES; pg++) {
#ifdef NAND_SECTOR_4K
                /* both sectors' records: the first 5152 bytes of the page */
                uint8_t st4 = page(WHERE(die, blk, pg), buf, SECT_RAW + META_READ);
                if (st4 == PPN_ST_ERASED)
                    break;
                if (!PPN_ST_OK(st4))
                    continue;
                for (unsigned h = 0; h < 2; h++) {
                    const uint8_t *m = buf + h * SECT_RAW + META_OFF;
                    uint32_t l = le32(m + NAND_LBA_OFF);
                    if (m[0] != T_USER || l >= MAX_LBA)
                        continue;
                    uint64_t s4 = meta_seq(m);
                    if (add_loose(s4, WHERE(die, blk, pg) << 1 | h, l))
                        return -1;
                    if (s4 < g->first)
                        g->first = s4;
                    if (s4 > g->last)
                        g->last = s4;
                }
                continue;
#endif
                uint8_t st = page(WHERE(die, blk, pg), buf, META_READ);
                if (st == PPN_ST_ERASED)
                    break;
                if (!PPN_ST_OK(st) || buf[META_OFF] != T_USER || le32(buf + META_OFF + NAND_LBA_OFF) >= MAX_LBA)
                    continue;
                uint64_t s = meta_seq(buf + META_OFF);
                if (add_loose(s, WHERE(die, blk, pg), le32(buf + META_OFF + NAND_LBA_OFF)))
                    return -1;
                if (s < g->first)
                    g->first = s;
                if (s > g->last)
                    g->last = s;
            }
        }
    }

    /* 3. groups with a table, oldest first; inside one, later entries are
     *    newer.  Two groups written at the same time: the pages' own
     *    sequences decide. */
    qsort(order, ntoc, sizeof(order[0]), by_first);
    for (unsigned n = 0; n < ntoc; n++) {
        unsigned blk = order[n];
        struct group *g = &groups[blk];
        for (unsigned i = 0; i < TOC_ENTRIES; i++) {
            uint32_t lba = tocs[blk][i], where = WHERE(i & 3, blk, i >> 2);
            if (lba >= MAX_LBA)
                continue;
            uint32_t old = l2p[lba];
            if (old != NOWHERE) {
                unsigned ob = old / PAGES % BLOCKS;
                if (ob != blk && groups[ob].last > g->first && seq_of(old) > seq_of(where))
                    continue;
            }
            l2p[lba] = where;
        }
    }
    free(tocs);

    /* 4. the pages of groups without a table, oldest first */
    qsort(loose, nloose, sizeof(*loose), by_seq);
#ifdef NAND_SECTOR_4K
    /* oldest first, so the newest copy of each sector is the one left */
    for (unsigned long n = 0; n < nloose; n++)
        l2p[loose[n].lba] = loose[n].where;   /* already where << 1 | half */
#else
    for (unsigned long n = 0; n < nloose; n++) {
        uint32_t old = l2p[loose[n].lba];
        if (old != NOWHERE) {
            struct group *og = &groups[old / PAGES % BLOCKS];
            if (og->kind == 1) {
                if (og->first > loose[n].seq)
                    continue;
                if (og->last > loose[n].seq && seq_of(old) > loose[n].seq)
                    continue;
            }
        }
        l2p[loose[n].lba] = loose[n].where;
    }
#endif
    free(loose);

    unsigned long mapped = 0;
    for (uint32_t l = 0; l < MAX_LBA; l++)
        mapped += l2p[l] != NOWHERE;
    fprintf(stderr, "k93nand: %u block groups by their tables, %u page by page (%lu pages), %lu settled by "
            "sequence; %lu logical blocks (%lu MiB); %lu reads, %lu bus failures, %.1f s\n",
            ntoc, nscan, nloose, nsettled / 2, mapped, (unsigned long)((uint64_t)mapped * LBA_SIZE >> 20), nreads,
            nfails, now() - t0);
    return nfails ? -1 : 0;
}

/* one logical block; zeros where iOS never wrote */
static int read_lba(uint32_t lba, uint8_t *out)
{
    static uint8_t buf[PAGE_RAW + 32] __attribute__((aligned(4)));
    static uint32_t have = NOWHERE;         /* the page in buf */
    if (lba >= MAX_LBA || l2p[lba] == NOWHERE) {
        memset(out, 0, LBA_SIZE);
        return 0;
    }
#ifdef NAND_SECTOR_4K
    uint32_t where = l2p[lba] >> 1, half = l2p[lba] & 1;
    const uint32_t base = half * SECT_RAW;
#else
    uint32_t where = l2p[lba];
    const uint32_t base = 0;
#endif
    if (have != where) {
        have = NOWHERE;
        uint8_t st = page(where, buf, PAGE_RAW);
        if (!PPN_ST_OK(st)) {
            fprintf(stderr, "k93nand: logical block %u at %u: status 0x%02x\n", lba, where, st);
            return -1;
        }
        have = where;
    }
    /* every sector is checked against its own record */
    const uint8_t *m = buf + base + META_OFF;
    if (m[0] != T_USER || le32(m + NAND_LBA_OFF) != lba) {
        fprintf(stderr, "k93nand: logical block %u at %u: type %u, block %u\n", lba, where, m[0],
                le32(m + NAND_LBA_OFF));
        return -1;
    }
    /* [META_OFF data][record][the rest] */
    memcpy(out, buf + base, META_OFF);
    memcpy(out + META_OFF, buf + base + META_OFF + 16, LBA_SIZE - META_OFF);
    return 0;
}

/* ---- LwVM ---------------------------------------------------------------- */

struct part {
    char name[40];
    uint64_t size;              /* bytes */
    uint32_t nchunks;
    uint16_t phys[1024];        /* partition chunk -> disk0 chunk */
};
static struct part parts[12];
static int nparts;

static int lwvm_load_at(uint32_t at)
{
    uint8_t h[LBA_SIZE];
    static const uint8_t magic[16] = { 0x6a, 0x90, 0x88, 0xcf, 0x8a, 0xfd, 0x63, 0x0a,
                                       0xe3, 0x51, 0xe2, 0x48, 0x87, 0xe0, 0xb9, 0x8b };
    if (read_lba(at, h) || memcmp(h, magic, 16)) {
        fprintf(stderr, "k93nand: no LwVM header in logical block %u\n", at);
        return -1;
    }
    uint32_t n = le32(h + 0x28);
    const uint8_t *map = h + 0x800;
    for (uint32_t i = 0; i < n && i < 12; i++) {
        struct part *p = &parts[i];
        const uint8_t *r = h + 0x200 + i * 0x80;
        uint64_t begin, end;
        memcpy(&begin, r + 32, 8);
        memcpy(&end, r + 40, 8);
        for (int c = 0; c < 36; c++)        /* UTF-16LE, ASCII in practice */
            p->name[c] = r[56 + 2 * c];
        p->name[36] = 0;
        p->nchunks = 0;
        for (int c = 0; c < 1024; c++) {
            uint16_t v = map[2 * c] | map[2 * c + 1] << 8;
            if (v == LWVM_HDR || v == LWVM_FREE || v >> 12 != i)
                continue;
            p->phys[v & 0xfff] = c;
            if ((v & 0xfff) + 1u > p->nchunks)
                p->nchunks = (v & 0xfff) + 1;
        }
        p->size = le64toh(end) - le64toh(begin);
        if (p->size > (uint64_t)p->nchunks * LWVM_CHUNK_LBAS * LBA_SIZE)
            p->size = (uint64_t)p->nchunks * LWVM_CHUNK_LBAS * LBA_SIZE;
    }
    nparts = n < 12 ? n : 12;
    return 0;
}

/*
 * iOS 6.1.3 on the 4S: sector 0's table has one partition, "LwVM", the
 * whole disk; the table iOS uses (System, Data) is in the last sector of
 * chunk 0, and its chunk map counts from sector 0 (System's HFSX header is
 * at sector 4096 = chunk 1).  Seen on the 4S, 2026-12-04.
 */
static int lwvm_load(void)
{
    if (lwvm_load_at(0))
        return -1;
    if (nparts == 1 && !strcmp(parts[0].name, "LwVM")) {
        fprintf(stderr, "k93nand: logical block 0 has only \"LwVM\": the table at %u\n", LWVM_CHUNK_LBAS - 1);
        return lwvm_load_at(LWVM_CHUNK_LBAS - 1);
    }
    return 0;
}

static struct part *part_by_name(const char *name)
{
    for (int i = 0; i < nparts; i++)
        if (!strcmp(parts[i].name, name))
            return &parts[i];
    return NULL;
}

/* len bytes of a partition from off, any alignment */
static int read_part(struct part *p, uint64_t off, uint8_t *out, uint32_t len)
{
    uint8_t b[LBA_SIZE];
    while (len) {
        uint64_t l = off / LBA_SIZE, c = l / LWVM_CHUNK_LBAS;
        if (c >= p->nchunks)
            return -1;
        uint32_t in = off % LBA_SIZE, n = LBA_SIZE - in < len ? LBA_SIZE - in : len;
        if (read_lba(p->phys[c] * LWVM_CHUNK_LBAS + l % LWVM_CHUNK_LBAS, b))
            return -1;
        memcpy(out, b + in, n);
        out += n;
        off += n;
        len -= n;
    }
    return 0;
}

/* ---- NBD (as the port's iosnand serves it) -------------------------------- */

static int read_full(int fd, void *buf, size_t n)
{
    for (size_t got = 0; got < n; ) {
        ssize_t r = read(fd, (uint8_t *)buf + got, n - got);
        if (r <= 0)
            return -1;
        got += r;
    }
    return 0;
}

static int write_full(int fd, const void *buf, size_t n)
{
    for (size_t put = 0; put < n; ) {
        ssize_t r = write(fd, (const uint8_t *)buf + put, n - put);
        if (r <= 0)
            return -1;
        put += r;
    }
    return 0;
}

struct export {
    struct part *p;
    int nbd, sock;
    pid_t child;
    char dev[24];
};

static int attach(struct export *e, int idx)
{
    int sv[2];
    char busy[48];
    /* a connected device has a pid in sysfs: never touch one (the store's) */
    snprintf(busy, sizeof(busy), "/sys/block/nbd%d/pid", idx);
    if (!access(busy, F_OK)) {
        fprintf(stderr, "k93nand: /dev/nbd%d is in use\n", idx);
        return -1;
    }
    snprintf(e->dev, sizeof(e->dev), "/dev/nbd%d", idx);
    e->nbd = open(e->dev, O_RDWR);
    if (e->nbd < 0) {
        perror(e->dev);
        return -1;
    }
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv)) {
        perror("socketpair");
        return -1;
    }
    if (ioctl(e->nbd, NBD_SET_BLKSIZE, 4096UL) ||
        ioctl(e->nbd, NBD_SET_SIZE_BLOCKS, (unsigned long)(e->p->size / 4096)) ||
        ioctl(e->nbd, NBD_SET_FLAGS, (unsigned long)(NBD_FLAG_HAS_FLAGS | NBD_FLAG_READ_ONLY)) ||
        ioctl(e->nbd, NBD_SET_SOCK, sv[0])) {
        perror("nbd ioctl (is the device in use?)");
        return -1;
    }
    e->child = fork();
    if (e->child == 0) {
        /* NBD_DO_IT runs the device until it is disconnected */
        close(sv[1]);
        ioctl(e->nbd, NBD_DO_IT);
        ioctl(e->nbd, NBD_CLEAR_QUE);
        ioctl(e->nbd, NBD_CLEAR_SOCK);
        _exit(0);
    }
    close(sv[0]);
    e->sock = sv[1];
    fprintf(stderr, "k93nand: %s = %s, %llu MB, read-only\n", e->dev, e->p->name,
            (unsigned long long)(e->p->size >> 20));
    return 0;
}

/* one request; -1 when the device went away */
static int serve_one(struct export *e)
{
    static uint8_t sbuf[1 << 20];
    uint8_t *buf = sbuf;
    struct nbd_request rq;
    struct nbd_reply rp = { htonl(NBD_REPLY_MAGIC), 0, { 0 } };
    if (read_full(e->sock, &rq, sizeof(rq)) || ntohl(rq.magic) != NBD_REQUEST_MAGIC)
        return -1;
    memcpy(rp.handle, rq.handle, sizeof(rp.handle));
    uint32_t type = ntohl(rq.type) & 0xffff, len = ntohl(rq.len);
    uint64_t from = be64toh(rq.from);
    switch (type) {
    case NBD_CMD_READ: {
        int r = 0;
        if (len > sizeof(sbuf) && !(buf = malloc(len)))
            rp.error = htonl(ENOMEM);
        else if (from + len > e->p->size || read_part(e->p, from, buf, len))
            rp.error = htonl(EIO);
        if (write_full(e->sock, &rp, sizeof(rp)) || (!rp.error && write_full(e->sock, buf, len)))
            r = -1;
        if (buf != sbuf)
            free(buf);
        return r;
    }
    case NBD_CMD_DISC:
        return -1;
    case NBD_CMD_WRITE:
        for (uint32_t left = len; left; ) {     /* swallow the data, refuse */
            uint32_t n = left < sizeof(sbuf) ? left : sizeof(sbuf);
            if (read_full(e->sock, buf, n))
                return -1;
            left -= n;
        }
        rp.error = htonl(EPERM);
        break;
    case NBD_CMD_FLUSH:
        break;
    default:
        rp.error = htonl(EPERM);
    }
    return write_full(e->sock, &rp, sizeof(rp));
}

static int serve(int first, char **names, int n)
{
    static char *deflt[] = { "System" };
    struct export ex[12];
    int nex = 0;
    if (!n) {
        names = deflt;
        n = 1;
    }
    for (int i = 0; i < n && nex < 12; i++) {
        struct part *p = part_by_name(names[i]);
        if (!p) {
            fprintf(stderr, "k93nand: no LwVM partition %s\n", names[i]);
            continue;
        }
        ex[nex].p = p;
        if (attach(&ex[nex], first + nex))
            return 1;
        nex++;
    }
    if (!nex)
        return 1;
    /* a server outlives the terminal that started it; TERM and INT stop it */
    signal(SIGHUP, SIG_IGN);
    if (getenv("K93NAND_PIDFILE")) {
        FILE *f = fopen(getenv("K93NAND_PIDFILE"), "w");
        if (f) {
            fprintf(f, "%d\n", (int)getpid());
            fclose(f);
        }
    }
    struct pollfd pf[12];
    while (!stop) {
        for (int i = 0; i < nex; i++)
            pf[i] = (struct pollfd){ ex[i].sock, POLLIN, 0 };
        if (poll(pf, nex, 1000) < 0)
            continue;
        for (int i = 0; i < nex; i++)
            if (pf[i].revents && ex[i].sock >= 0 && serve_one(&ex[i])) {
                close(ex[i].sock);
                ex[i].sock = -1;
            }
        int alive = 0;
        for (int i = 0; i < nex; i++)
            alive += ex[i].sock >= 0;
        if (!alive)
            break;
    }
    for (int i = 0; i < nex; i++) {
        ioctl(ex[i].nbd, NBD_DISCONNECT);
        if (ex[i].sock >= 0)
            close(ex[i].sock);
        waitpid(ex[i].child, NULL, 0);
    }
    fprintf(stderr, "k93nand: stopped; %lu page reads, %lu bus failures\n", nreads, nfails);
    return 0;
}

/* ---- main ---------------------------------------------------------------- */

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: k93nand parts | map | read LBA [N] | serve [-n FIRST] [PARTITION...]\n");
        return 2;
    }
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    signal(SIGHUP, on_signal);
    signal(SIGPIPE, SIG_IGN);
    ppn_open();
    for (int bus = 0; bus < PPN_BUSES; bus++)
        if (!ppn_claim(bus) || !geometry_ok(bus))
            return 1;
    if (mount_map())
        return 1;
    if (!strcmp(argv[1], "map"))
        return write_full(1, l2p, MAX_LBA * sizeof(*l2p)) ? 1 : 0;
    if (!strcmp(argv[1], "read") && argc >= 3) {
        uint32_t lba = strtoul(argv[2], NULL, 0), n = argc > 3 ? strtoul(argv[3], NULL, 0) : 1;
        uint8_t b[LBA_SIZE];
        for (uint32_t i = 0; i < n && !stop; i++)
            if (read_lba(lba + i, b) || write_full(1, b, LBA_SIZE))
                return 1;
        return 0;
    }
    if (lwvm_load())
        return 1;
    if (!strcmp(argv[1], "parts")) {
        for (int i = 0; i < nparts; i++)
            printf("%-10s %6llu MB  %u chunks\n", parts[i].name,
                   (unsigned long long)(parts[i].size >> 20), parts[i].nchunks);
        return 0;
    }
    if (!strcmp(argv[1], "serve")) {
        int first = 4, a = 2;
        if (argc > 3 && !strcmp(argv[2], "-n")) {
            first = atoi(argv[3]);
            a = 4;
        }
        return serve(first, argv + a, argc - a);
    }
    fprintf(stderr, "k93nand: unknown command %s\n", argv[1]);
    return 2;
}
