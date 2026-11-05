/* exFAT free-cluster search and count, fuzzed (driven by
 * tests/fatfs/bitmap_fuzz.py): gbaSD's FatFs on a RAM disk formatted with
 * f_mkfs (exFAT, 512-byte to 4 KiB clusters, cluster counts that are not a
 * multiple of 8 or 32), the allocation bitmap then overwritten with a fill
 * pattern (random, fragmented, all used but one cluster or one run at a
 * chosen place, free space only at the end, full, empty; the bits past the
 * last cluster in the last byte set at random), the allocation hint
 * (fs->last_clst) set, then one operation:
 *   G   f_getfree
 *   GW  f_getfree, then W (the hint f_getfree leaves must not change where W lands)
 *   W   a new file, K clusters written with f_write (create_chain: a new chain,
 *       then stretches; fragmented when the free space is)
 *   E   a new file, f_expand of K clusters (find_bitmap with ncl = K)
 *   E0  f_expand with opt 0 (no allocation), then W
 *   WG  W, and before the file is closed (its bitmap changes still in the
 *       window, not on the card) f_getfree with the free count forgotten
 * and each result is checked against a model computed here from the bitmap
 * (free count; the clusters taken: the first free one at or after the hint,
 * going round once, then each next one after the last; f_expand: the first
 * run of K free clusters from the hint, not crossing the last cluster).
 *   bitmap_fuzz SEED CASES     one line per case:
 *     "case N op=.. clusters=.. hint=.. k=.. pat=.. res=.. sclust=.. last=.. free=..
 *      img=HASH wseq=HASH reads=SECTORS calls=CALLS ref=ok|WRAP|FAIL ..."
 *   img: the whole disk after the operation; wseq: every sector write in order
 *   (number and data). ref=WRAP (GBASD_FF_FAST_EXFAT_FREE 0 only): R0.15's
 *   find_bitmap goes on with a run at the last cluster at cluster 2, so its
 *   f_expand differs from the model (a block past the end of the volume, or
 *   FR_INT_ERR when the bits past the last cluster are set). Only possible
 *   when cluster 2 is free: the fuzz allows it (pattern 7), a real card never
 *   has it (the bitmap is there).
 * Exit 1 when a FatFs call fails unexpectedly; ref=FAIL lines are judged by
 * the driver. */
#include "ff.h"
#include "diskio.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXSECT 100000
static unsigned char disk[(size_t)MAXSECT * 512];
static long sectors;
static unsigned long long reads, calls, wseq;

static unsigned long long hash_disk(void) {
	unsigned long long h = 0x9E3779B97F4A7C15ull, w;
	for (size_t i = 0; i < (size_t)sectors * 512; i += 8) { memcpy(&w, disk + i, 8); h = (h ^ w) * 0xff51afd7ed558ccdull; h ^= h >> 29; }
	return h;
}
static unsigned long long fnv(unsigned long long h, const void *p, size_t n) {
	const unsigned char *c = p;
	while (n--) h = (h ^ *c++) * 0x100000001b3ull;
	return h;
}

DSTATUS disk_initialize(BYTE d) { return d ? STA_NOINIT : 0; }
DSTATUS disk_status(BYTE d) { return d ? STA_NOINIT : 0; }
DRESULT disk_read(BYTE d, BYTE *b, LBA_t s, UINT n) {
	if (d || (long)(s + n) > sectors) return RES_PARERR;
	memcpy(b, disk + (size_t)s * 512, (size_t)n * 512);
	reads += n; calls++;
	return RES_OK;
}
DRESULT disk_write(BYTE d, const BYTE *b, LBA_t s, UINT n) {
	if (d || (long)(s + n) > sectors) return RES_PARERR;
	for (UINT i = 0; i < n; ++i) {
		LBA_t x = s + i;
		wseq = fnv(wseq, &x, sizeof x);
		wseq = fnv(wseq, b + (size_t)i * 512, 512);
	}
	memcpy(disk + (size_t)s * 512, b, (size_t)n * 512);
	return RES_OK;
}
DRESULT disk_ioctl(BYTE d, BYTE c, void *b) {
	if (d) return RES_PARERR;
	if (c == CTRL_SYNC) return RES_OK;
	if (c == GET_SECTOR_COUNT) { *(LBA_t *)b = (LBA_t)sectors; return RES_OK; }
	if (c == GET_SECTOR_SIZE) { *(WORD *)b = 512; return RES_OK; }
	if (c == GET_BLOCK_SIZE) { *(DWORD *)b = 1; return RES_OK; }
	return RES_PARERR;
}
DWORD get_fattime(void) { return (DWORD)(46 << 25 | 1 << 21 | 1 << 16); }

static unsigned long long rs;
static unsigned long long rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static unsigned long rn(unsigned long n) { return n ? (unsigned long)(rnd() % n) : 0; }

static FATFS fs;
static FIL fil;
static DWORD nbit;			/* clusters */
static LBA_t bitbase;
static unsigned char *bits;	/* 1: in use, per cluster - 2 */
static unsigned char *before;

static void die(const char *what, FRESULT r) { printf("FAIL %s: FRESULT %d\n", what, (int)r); exit(1); }

static int bit_on_disk(DWORD i) { return disk[(size_t)bitbase * 512 + i / 8] >> (i % 8) & 1; }

/* The model. First free cluster index at or after s, going round once (-1: none). */
static long ref_next(DWORD s) {
	for (DWORD n = 0; n < nbit; n++) {
		DWORD i = (s + n) % nbit;
		if (!bits[i]) return (long)i;
	}
	return -1;
}
/* First run of k free from s to the end, then from 0 to s - 1 (runs end at the last cluster and at s). */
static long ref_run(DWORD s, DWORD k) {
	DWORD a, ctr = 0, st = s;
	for (a = s; a < nbit; a++) {
		if (bits[a]) { ctr = 0; st = a + 1; } else if (++ctr == k) return (long)st;
	}
	ctr = 0; st = 0;
	for (a = 0; a < s; a++) {
		if (bits[a]) { ctr = 0; st = a + 1; } else if (++ctr == k) return (long)st;
	}
	return -1;
}
/* R0.15's find_bitmap: the same, but a run at the last cluster goes on at cluster 2. */
static long ref_run_r015(DWORD s, DWORD k) {
	DWORD a, n, ctr = 0, st = s;
	for (n = 0, a = s; n < nbit; n++, a = (a + 1) % nbit) {
		if (bits[a]) { ctr = 0; st = (a + 1) % nbit; } else if (++ctr == k) return (long)st;
	}
	return -1;
}
static DWORD start_of(DWORD hint) { return (hint < 2 || hint >= fs.n_fatent) ? 0 : hint - 2; }

static void mount(void) {
	FRESULT r = f_mount(&fs, "", 1);
	if (r) die("mount", r);
}

static void write_pattern(int pat, DWORD k, DWORD *where) {
	DWORD i, x, len;
	unsigned long d;
	static const unsigned long dens[] = {500, 900, 990, 999};
	switch (pat) {
	case 0:	/* random */
		d = dens[rn(4)];
		for (i = 0; i < nbit; i++) bits[i] = rn(1000) < d;
		break;
	case 1:	/* fragmented: used runs, free runs around k */
		for (i = 0; i < nbit; ) {
			len = 1 + (DWORD)rn(300);
			for (x = 0; x < len && i < nbit; x++) bits[i++] = 1;
			len = 1 + (DWORD)rn(k + 2);
			for (x = 0; x < len && i < nbit; x++) bits[i++] = 0;
		}
		break;
	case 2: case 3: {	/* all used but one cluster / one run of k - 1, k or k + 1 at a chosen place */
		DWORD sb = 4096, at;
		switch (rn(9)) {
		case 0: at = 0; break;
		case 1: at = nbit - 1; break;
		case 2: at = nbit ? (DWORD)rn(nbit / sb + 1) * sb : 0; break;
		case 3: at = (DWORD)rn(nbit / sb + 1) * sb - 1; break;
		case 4: at = (DWORD)rn(nbit / 32 + 1) * 32 - 1; break;
		case 5: at = (DWORD)rn(nbit / 32 + 1) * 32; break;
		case 6: at = (DWORD)rn(nbit / 8 + 1) * 8 + 7; break;
		case 7: at = nbit - 1 - (DWORD)rn(40); break;
		default: at = (DWORD)rn(nbit); break;
		}
		if (at >= nbit) at = nbit - 1;
		len = pat == 2 ? 1 : (DWORD)(k - 1 + rn(3));
		if (!len) len = 1;
		memset(bits, 1, nbit);
		for (x = 0; x < len && at + x < nbit; x++) bits[at + x] = 0;
		*where = at;
		break;
	}
	case 4:	/* free only at the end (a filled card) */
		len = 1 + (DWORD)rn(nbit / 4 + 1);
		memset(bits, 1, nbit);
		for (x = 0; x < len; x++) bits[nbit - 1 - x] = 0;
		*where = nbit - len;
		break;
	case 5: memset(bits, 1, nbit); break;	/* full */
	case 6: memset(bits, 0, nbit); break;	/* empty */
	case 7:	/* a run at the end and one at cluster 2 (only R0.15 joins them) */
		memset(bits, 1, nbit);
		len = 1 + (DWORD)rn(k);
		for (x = 0; x < len; x++) bits[nbit - 1 - x] = 0;
		for (x = 0; x < k - len + rn(2) && x < nbit; x++) bits[x] = 0;
		*where = nbit - len;
		break;
	}
	/* What f_mkfs took (bitmap, up-case table, root) stays in use, except in pattern 7 */
	for (i = 0; i < nbit; i++) if (before[i] && pat != 7) bits[i] = 1;
	for (i = 0; i < nbit; i++) {
		unsigned char *b = &disk[(size_t)bitbase * 512 + i / 8];
		*b = (unsigned char)((*b & ~(1u << (i % 8))) | (unsigned)bits[i] << (i % 8));
	}
	for (i = nbit; i % 8; i++) {	/* bits past the last cluster: anything */
		unsigned char *b = &disk[(size_t)bitbase * 512 + i / 8];
		*b = (unsigned char)((*b & ~(1u << (i % 8))) | (unsigned)rn(2) << (i % 8));
	}
}

/* New clusters as the bitmap shows them (in order of cluster number). */
static int check_taken(const DWORD *want, DWORD n, char *out, size_t outn) {
	DWORD i, got = 0;
	int ok = 1;
	unsigned char *mark = calloc(nbit, 1);
	for (i = 0; i < n; i++) mark[want[i]] = 1;
	for (i = 0; i < nbit; i++) {
		int now = bit_on_disk(i);
		if (now != (bits[i] | mark[i])) { ok = 0; snprintf(out, outn, " bitmap@%lu=%d", (unsigned long)i + 2, now); break; }
		if (now && !bits[i]) got++;
	}
	free(mark);
	if (ok && got != n) { ok = 0; snprintf(out, outn, " taken=%lu want=%lu", (unsigned long)got, (unsigned long)n); }
	return ok;
}

int main(int argc, char **argv) {
	if (argc != 3) { fprintf(stderr, "usage: bitmap_fuzz SEED CASES\n"); return 2; }
	unsigned long seed = strtoul(argv[1], 0, 0), ncases = strtoul(argv[2], 0, 0);
	static BYTE work[FF_MAX_SS * 8];
	static const char *ops[] = {"G", "GW", "W", "E", "E0", "WG"};
	for (unsigned long c = 0; c < ncases; c++) {
		rs = (seed * 1000003ull + c) * 0x9E3779B97F4A7C15ull | 1;
		for (int w = 0; w < 4; w++) rnd();
		static const UINT aus[] = {512, 512, 512, 1024, 4096};
		UINT au = aus[rn(5)];
		sectors = 8192 + (long)rn(au == 512 ? MAXSECT - 8192 : 40000);
		MKFS_PARM opt = {FM_EXFAT, 0, 0, 0, au};
		memset(disk, 0, (size_t)sectors * 512);
		FRESULT r = f_mkfs("", &opt, work, sizeof work);
		if (r) die("mkfs", r);
		mount();
		nbit = fs.n_fatent - 2; bitbase = fs.bitbase;
		f_unmount("");
		bits = malloc(nbit); before = malloc(nbit);
		for (DWORD i = 0; i < nbit; i++) before[i] = (unsigned char)bit_on_disk(i);

		int op = (int)rn(6), pat = (int)rn(8);
		DWORD k = op == 3 || op == 4 ? 1 + (DWORD)rn(rn(4) ? 40 : 400) : 1 + (DWORD)rn(rn(4) ? 8 : 40), where = (DWORD)rn(nbit);
		if (pat == 7) op = 3;
		write_pattern(pat, k, &where);
		mount();
		DWORD hint;
		switch (rn(9)) {
		case 0: hint = 0xFFFFFFFF; break;	/* after a mount */
		case 1: hint = 0; break;
		case 2: hint = 1; break;
		case 3: hint = 2; break;
		case 4: hint = fs.n_fatent - 1; break;
		case 5: hint = fs.n_fatent; break;
		case 6: hint = where + 2 - (where ? (DWORD)rn(2) : 0); break;
		case 7: hint = where + 3 < fs.n_fatent ? where + 3 : 2; break;
		default: hint = 2 + (DWORD)rn(nbit); break;
		}
		if (pat == 7) hint = where + 2 - (DWORD)rn(3);
		fs.last_clst = hint;
		reads = calls = 0; wseq = 0xcbf29ce484222325ull;
		char note[200] = "";
		const char *ref = "ok";
		long res = 0, nfree = -1;
		DWORD sclust = 0, cs = (DWORD)fs.csize * 512u;
		DWORD freebits = 0;
		for (DWORD i = 0; i < nbit; i++) freebits += !bits[i];
		if (op <= 1) {	/* G, GW */
			DWORD n;
			FATFS *pf;
			if ((r = f_getfree("", &n, &pf))) die("getfree", r);
			nfree = (long)n;
			if (n != freebits) { ref = "FAIL"; snprintf(note, sizeof note, " free_want=%lu", (unsigned long)freebits); }
		}
		DWORD hint_now = fs.last_clst;
		if (op == 4) {	/* E0: f_expand without allocation, then W */
			if ((r = f_open(&fil, "/E0.BIN", FA_WRITE | FA_CREATE_NEW))) die("open", r);
			long want = ref_run(start_of(hint_now), k);
			r = f_expand(&fil, (FSIZE_t)k * cs, 0);
			res = r;
			if (want < 0 ? r != FR_DENIED : r != FR_OK || fs.last_clst != (DWORD)want + 1) {
				ref = "FAIL"; snprintf(note, sizeof note, " e0_want=%ld last=%lu", want, (unsigned long)fs.last_clst);
			}
			f_close(&fil);
			hint_now = fs.last_clst;
		}
		if (op == 1 || op == 2 || op == 4 || op == 5) {	/* W */
			DWORD *want = malloc(sizeof(DWORD) * (k + 1)), n = 0;
			long nx = ref_next(start_of(hint_now));
			while (nx >= 0 && n < k) {	/* the model: first free from the hint, then after each */
				want[n++] = (DWORD)nx;
				bits[nx] = 1;
				nx = ref_next((DWORD)nx);
			}
			for (DWORD i = 0; i < n; i++) bits[want[i]] = 0;
			if ((r = f_open(&fil, "/W.BIN", FA_WRITE | FA_CREATE_NEW))) die("open", r);
			static unsigned char buf[4096];
			UINT bw;
			DWORD left = k * cs, done = 0;
			while (left) {
				UINT m = left < sizeof buf ? left : sizeof buf;
				memset(buf, (int)(done & 255), m);
				if ((r = f_write(&fil, buf, m, &bw))) die("write", r);
				done += bw; left -= m;
				if (bw < m) break;
			}
			sclust = fil.obj.sclust;
			if (op == 5) {	/* WG: f_getfree while the window holds the bitmap changes of the open file */
				DWORD nf;
				FATFS *pf;
				fs.free_clst = 0xFFFFFFFF;
				if ((r = f_getfree("", &nf, &pf))) die("getfree", r);
				nfree = (long)nf;
				if (nf != freebits - (DWORD)((done + cs - 1) / cs)) {
					ref = "FAIL"; snprintf(note, sizeof note, " wg_free_want=%lu", (unsigned long)(freebits - (done + cs - 1) / cs));
				}
			}
			if ((r = f_close(&fil))) die("close", r);
			res = (long)((done + cs - 1) / cs);
			if (*ref != 'o') {
			} else if (res != (long)n || (n && sclust != want[0] + 2) || (n && fs.last_clst != want[n - 1] + 2)) {
				ref = "FAIL";
				snprintf(note, sizeof note, " w_want=%lu first=%ld last=%ld", (unsigned long)n, n ? (long)want[0] + 2 : -1L,
				         n ? (long)want[n - 1] + 2 : -1L);
			} else if (!check_taken(want, n, note, sizeof note)) ref = "FAIL";
			free(want);
		}
		if (op == 3) {	/* E */
			long want = ref_run(start_of(hint_now), k);
			if ((r = f_open(&fil, "/E.BIN", FA_WRITE | FA_CREATE_NEW))) die("open", r);
			r = f_expand(&fil, (FSIZE_t)k * cs, 1);
			res = r;
			sclust = fil.obj.sclust;
			f_close(&fil);
			if (!GBASD_FF_FAST_EXFAT_FREE && ref_run_r015(start_of(hint_now), k) != want) {
				ref = "WRAP";	/* R0.15 joins a run at the last cluster to one at cluster 2 */
			} else if (want < 0 ? r != FR_DENIED : r != FR_OK || sclust != (DWORD)want + 2) {
				ref = "FAIL"; snprintf(note, sizeof note, " e_want=%ld", want >= 0 ? want + 2 : -1L);
			} else if (r == FR_OK) {
				DWORD *t = malloc(sizeof(DWORD) * k);
				for (DWORD i = 0; i < k; i++) t[i] = (DWORD)want + i;
				if (!check_taken(t, k, note, sizeof note)) ref = "FAIL";
				free(t);
			}
		}
		unsigned long long rd = reads, cl = calls;
		if ((r = f_unmount(""))) die("unmount", r);
		printf("case %lu op=%s clusters=%lu cs=%lu hint=%lu k=%lu pat=%d res=%ld sclust=%lu last=%lu free=%ld img=%016llx "
		       "wseq=%016llx reads=%llu calls=%llu ref=%s%s\n", c, ops[op], (unsigned long)nbit, (unsigned long)cs,
		       (unsigned long)hint, (unsigned long)k, pat, res, (unsigned long)sclust, (unsigned long)fs.last_clst, nfree,
		       hash_disk(), wseq, rd, cl, ref, note);
		free(bits); free(before);
	}
	return 0;
}
