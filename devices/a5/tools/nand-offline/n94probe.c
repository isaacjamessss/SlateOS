// SPDX-License-Identifier: GPL-2.0-only
/*
 * n94probe: the Swiss FTL core, read-only, on a raw dump of the iPhone 4S's
 * NAND (tools/nand/n94dump.py layout), checked against an independent map.
 *
 *   n94probe DUMPDIR                 mount; say what was found
 *   n94probe DUMPDIR K93MAP          and compare every LBA with k93nand's map
 *                                    (u32 a sector: where << 1 | half, where =
 *                                    (die * 2064 + block) * 256 + page)
 *   n94probe DUMPDIR - VFLDUMP       print the VFL blocks' pages (to find the
 *                                    SLC -> MLC page order)
 *
 * Build: make -f Makefile.n94 n94probe.  Nothing is ever written.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "sftl.h"
#include "sftl_port.h"

#define RAW_PAGE	8224
#define NSEG		5
#define UNITS		2

static int fd[2][2][NSEG], sfd[2][2][NSEG];
/* SLC reads (bit 21 of the row): the VFL blocks, dumped apart in DUMPDIR/slc */
static int lfd[2][2][NSEG], lsfd[2][2][NSEG];
static unsigned long nreads;

static int seg_index(unsigned int block)
{
	int s = block / 500;

	return s < NSEG ? s : NSEG - 1;
}

/* SLC page k as an MLC row; the mini's order, overridable for this package */
static int slc_mode;
static unsigned int slc_to_mlc(unsigned int k)
{
	if (slc_mode == 1)
		return k;
	return k < 4 ? k : (k % 2 == 0 ? 2 * k - 2 : 2 * k - 3);
}

static int raw_page_in(int (*f)[2][NSEG], int (*sf)[2][NSEG], unsigned int bank,
		       unsigned int block, unsigned int page, u8 *raw, u8 *st)
{
	unsigned int bus = bank & 1, cau = bank >> 1;
	int s = seg_index(block);
	off_t off = (off_t)(block - s * 500) * 256 + page;

	if (pread(f[bus][cau][s], raw, RAW_PAGE, off * RAW_PAGE) != RAW_PAGE)
		return -EIO;
	if (pread(sf[bus][cau][s], st, 1, off) != 1)
		return -EIO;
	return 0;
}

static int raw_page(unsigned int bank, unsigned int block, unsigned int page,
		    u8 *raw, u8 *st)
{
	return raw_page_in(fd, sfd, bank, block, page, raw, st);
}

static int dev_read(void *hw, unsigned int bank, unsigned int block, unsigned int page,
		    bool slc, u8 *data, u8 *meta, u8 *status)
{
	u8 raw[RAW_PAGE], st;
	int u;

	nreads++;
	if (slc ? raw_page_in(lfd, lsfd, bank, block, page, raw, &st)
		: raw_page(bank, block, page, raw, &st))
		return -EIO;
	for (u = 0; u < UNITS; u++) {
		const u8 *r = raw + u * 4112;

		if (data) {
			memcpy(data + u * 4096, r, 1024);
			memcpy(data + u * 4096 + 1024, r + 1040, 3072);
		}
		if (meta)
			memcpy(meta + u * 16, r + 1024, 16);
	}
	if (slc && st == 0x61)
		st = SFTL_ST_OK;
	*status = st;
	return 0;
}

static int dev_erase(void *hw, unsigned int bank, unsigned int block)
{
	return -EROFS;
}

static int dev_program(void *hw, const struct sftl_prog *p, unsigned int n)
{
	return -EROFS;
}

static const struct sftl_ops ops = {
	.read_page = dev_read,
	.erase_block = dev_erase,
	.program = dev_program,
};

static int open_dump(const char *dir)
{
	static const int bases[NSEG] = { 0, 500, 1000, 1500, 2000 };
	char p[1024];
	int b, c, s;

	for (b = 0; b < 2; b++)
		for (c = 0; c < 2; c++)
			for (s = 0; s < NSEG; s++) {
				snprintf(p, sizeof(p), "%s/bus%d-cau%d.b%d.bin", dir, b, c, bases[s]);
				fd[b][c][s] = open(p, O_RDONLY);
				snprintf(p, sizeof(p), "%s/bus%d-cau%d.b%d.bin.st", dir, b, c, bases[s]);
				sfd[b][c][s] = open(p, O_RDONLY);
				if (fd[b][c][s] < 0 || sfd[b][c][s] < 0) {
					perror(p);
					return -1;
				}
				snprintf(p, sizeof(p), "%s/slc/bus%d-cau%d.b%d.bin", dir, b, c, bases[s]);
				lfd[b][c][s] = open(p, O_RDONLY);
				snprintf(p, sizeof(p), "%s/slc/bus%d-cau%d.b%d.bin.st", dir, b, c, bases[s]);
				lsfd[b][c][s] = open(p, O_RDONLY);
			}
	return 0;
}

static void vfl_dump(void)
{
	unsigned int bank, blk, pg;
	u8 raw[RAW_PAGE], st;

	for (bank = 0; bank < 4; bank++)
		for (blk = SFTL_VFL_BLOCK_A; blk <= SFTL_VFL_BLOCK_B; blk++)
			for (pg = 0; pg < 256; pg++) {
				if (raw_page(bank, blk, pg, raw, &st) || st == 0x49)
					continue;
				printf("bank %u block %u mlc page %3u st %02x meta0 ", bank, blk, pg, st);
				for (int i = 0; i < 16; i++)
					printf("%02x", raw[1024 + i]);
				printf("  data0 ");
				for (int i = 0; i < 16; i++)
					printf("%02x", raw[i]);
				printf("\n");
			}
}

static int compare(struct sftl *fs, const char *k93map)
{
	FILE *f = fopen(k93map, "rb");
	u32 lba, ref, n = 0, same = 0, diff = 0, only_k = 0, only_s = 0;

	if (!f) {
		perror(k93map);
		return 1;
	}
	for (lba = 0; fread(&ref, 4, 1, f) == 1; lba++) {
		u32 vba = lba < fs->total_lbas ? sftl_map_get(&fs->map, lba) : SFTL_UNMAPPED;
		u32 mine = 0xffffffffu, bank, page, slot;

		if (vba != SFTL_UNMAPPED && sftl_locate(fs, vba, &bank, &page, &slot))
			mine = (((bank * SFTL_BLOCKS + sftl_sb_of(vba)) * 256 + page) << 1) | slot;
		if (ref == 0xffffffffu && mine == 0xffffffffu)
			continue;
		n++;
		if (ref == mine)
			same++;
		else if (ref == 0xffffffffu)
			only_s++;
		else if (mine == 0xffffffffu)
			only_k++;
		else {
			if (diff < 10 || getenv("N94_ALLDIFF"))
				printf("  lba %u: k93nand %#x, sftl %#x (vba %#x)\n", lba, ref, mine, vba);
			diff++;
		}
	}
	fclose(f);
	printf("compared %u mapped LBAs: %u same, %u different, %u only k93nand, %u only sftl\n",
	       n, same, diff, only_k, only_s);
	return diff || only_k || only_s;
}

int main(int argc, char **argv)
{
	static struct sftl fs;
	int ret;

	if (argc < 2) {
		fprintf(stderr, "usage: n94probe DUMPDIR [K93MAP | - VFLDUMP]\n");
		return 2;
	}
	if (getenv("N94_SLC_LINEAR"))
		slc_mode = 1;
	if (open_dump(argv[1]))
		return 1;
	if (argc > 3 && !strcmp(argv[2], "-")) {
		vfl_dump();
		return 0;
	}
	if (argc > 2 && !strcmp(argv[2], "ctxcheck")) {
		/* rebuild iOS's last context from what was loaded from it, compare */
		static u8 pages[SFTL_CTX_MAX_PAGES * SFTL_PAGE_SIZE], metas[SFTL_CTX_MAX_PAGES * SFTL_META_PAGE];
		static u8 d[SFTL_PAGE_SIZE], m[SFTL_META_PAGE];
		u32 n, i, bad = 0, badm = 0, firstbad = ~0u;

		ret = sftl_init(&fs, &ops, NULL);
		ret = ret ?: sftl_load_vfl(&fs);
		ret = ret ?: sftl_scan(&fs);
		ret = ret ?: sftl_load_context(&fs);
		if (ret) {
			printf("load: %d\n", ret);
			return 1;
		}
		ret = sftl_ctx_build(&fs, fs.ctx_sb, fs.ctx_weave, pages, metas, &n);
		printf("built context: %d, %u LBAs (iOS's: %u)\n", ret, n, fs.ctx_lbas);
		for (i = 0; i < n; i++) {
			u32 bank, page, slot;
			u8 st;

			sftl_locate(&fs, sftl_vba(fs.ctx_sb, i), &bank, &page, &slot);
			dev_read(NULL, bank, fs.ctx_sb, page, false, d, m, &st);
			if (memcmp(d + slot * SFTL_LBA_SIZE, pages + (size_t)i * SFTL_LBA_SIZE, SFTL_LBA_SIZE)) {
				if (firstbad == ~0u)
					firstbad = i;
				bad++;
			}
			if (memcmp(m + slot * SFTL_META_LBA, metas + i * SFTL_META_LBA, SFTL_META_LBA)) {
				badm++;
				if (badm <= 3) {
					printf("  meta %u media ", i);
					for (int k = 0; k < 16; k++) printf("%02x", m[slot * 16 + k]);
					printf(" built ");
					for (int k = 0; k < 16; k++) printf("%02x", metas[i * 16 + k]);
					printf("\n");
				}
			}
		}
		printf("data: %u of %u LBAs differ (first %d); records: %u differ\n", bad, n, (int)firstbad, badm);
		if (getenv("N94_CTXOUT")) {
			FILE *fb = fopen("ctx-built.bin", "wb"), *fm = fopen("ctx-media.bin", "wb");
			for (i = 0; i < n; i++) {
				u32 bank, page, slot;
				u8 st;
				sftl_locate(&fs, sftl_vba(fs.ctx_sb, i), &bank, &page, &slot);
				dev_read(NULL, bank, fs.ctx_sb, page, false, d, m, &st);
				fwrite(d + slot * SFTL_LBA_SIZE, 1, SFTL_LBA_SIZE, fm);
				fwrite(pages + (size_t)i * SFTL_LBA_SIZE, 1, SFTL_LBA_SIZE, fb);
			}
			fclose(fb);
			fclose(fm);
		}
		for (i = 0; i < n && getenv("N94_CTXDIFF"); i++) {
			u32 bank, page, slot, k, shown = 0, cnt = 0;
			u8 st;
			const u8 *b = pages + (size_t)i * SFTL_LBA_SIZE;

			sftl_locate(&fs, sftl_vba(fs.ctx_sb, i), &bank, &page, &slot);
			dev_read(NULL, bank, fs.ctx_sb, page, false, d, m, &st);
			for (k = 0; k < SFTL_LBA_SIZE; k += 4)
				if (memcmp(d + slot * SFTL_LBA_SIZE + k, b + k, 4)) {
					cnt++;
					if (shown++ < 4)
						printf("  LBA %2u +%#06x media %08x built %08x\n", i, k,
						       sftl_get32(d + slot * SFTL_LBA_SIZE + k), sftl_get32(b + k));
				}
			if (cnt)
				printf("  LBA %2u: %u words differ\n", i, cnt);
		}
		if (firstbad != ~0u) {
			u32 bank, page, slot;
			u8 st;
			const u8 *b = pages + (size_t)firstbad * SFTL_LBA_SIZE;

			sftl_locate(&fs, sftl_vba(fs.ctx_sb, firstbad), &bank, &page, &slot);
			dev_read(NULL, bank, fs.ctx_sb, page, false, d, m, &st);
			for (i = 0; i < SFTL_LBA_SIZE; i++)
				if (d[slot * SFTL_LBA_SIZE + i] != b[i]) {
					printf("  first byte that differs: LBA %u +%#x media %02x built %02x\n",
					       firstbad, i, d[slot * SFTL_LBA_SIZE + i], b[i]);
					break;
				}
		}
		return bad || badm;
	}
	ret = sftl_init(&fs, &ops, NULL);
	if (!ret && getenv("N94_STEPS")) {
		unsigned int i, w = 0;
		ret = sftl_load_vfl(&fs);
		printf("vfl: %d, reported %u\n", ret, fs.reported_lbas);
		for (i = 0; i < SFTL_NUM_SB; i++)
			w += fs.shape[i].width != 0;
		printf("superblocks with a shape: %u; sb 1974 width %u banks %u %u %u %u\n", w,
		       fs.shape[1974].width, fs.shape[1974].bank[0], fs.shape[1974].bank[1],
		       fs.shape[1974].bank[2], fs.shape[1974].bank[3]);
		if (!ret)
			ret = sftl_scan(&fs);
		printf("scan: %d, %u context superblocks:", ret, fs.n_ctx);
		for (i = 0; i < fs.n_ctx; i++)
			printf(" %u", fs.ctx_list[i]);
		printf("; sb 1974 first type %#x flags %#x\n", fs.probe[1974].first_type, fs.probe[1974].flags);
		if (!ret)
			ret = sftl_load_context(&fs);
		printf("context: %d\n", ret);
		if (!ret)
			ret = sftl_replay(&fs);
	} else if (!ret)
		ret = sftl_mount(&fs);
	printf("mount: %d; %lu page reads; reported LBAs %u, total %u, context sb %u, %u context LBAs, "
	       "tree %u runs, replayed %u\n", ret, nreads, fs.reported_lbas, fs.total_lbas, fs.ctx_sb,
	       fs.ctx_lbas, fs.tree_runs, fs.replay_applied);
	if (ret)
		return 1;
	printf("mapped LBAs: %u\n", sftl_map_count_mapped(&fs.map, fs.total_lbas));
	if (argc > 2)
		return compare(&fs, argv[2]);
	return 0;
}
