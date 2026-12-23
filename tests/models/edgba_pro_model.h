/* Copyright (C) 2026 halimj. gbaSD, GPL-3.0-or-later. TEST ONLY: EverDrive GBA
 * Pro model for the exact-ROM mGBA runners (-DEDGBA_MODEL -DEDGBA_PRO_MODEL).
 *
 * Built from krikzz's gba-pro-pub (edio/everdrive.c, MIT): registers at
 * 0x08000080, there after CMODE was set to 0xAB or 0xAC, and the MCU's file
 * commands over the FIFO. The MCU's file system is FatFs here, on SD_IMAGE,
 * with one open file and one loaded folder. This is a reading of krikzz's
 * code, not a hardware specification.
 * Stricter than hardware on purpose (exit codes 80..99): an unknown command,
 * a read of the ROM or code running in it while the MCU uses the cart RAM,
 * an MCU write into the program itself, a read of an empty FIFO.
 * Options (env): SD_IMAGE (empty: no card), SD_ALLOW_INDEX_WRITES (otherwise
 * writes stay in memory), EDPRO_FAIL_READ (the n-th file read fails) with
 * EDPRO_FAIL_COUNT, EDPRO_FAIL_CHANGE (the n-th new folder, deletion or file
 * copy fails, a copy half way; EDPRO_FAIL_COUNT too), EDPRO_CUT (at the n-th
 * the power goes: exit code 77), SD_READONLY (every write fails), EDPRO_TRACE=1 (every command), EDPRO_TIME (YYMMDDhhmmss) or RTC
 * (unix seconds): the clock. */
#include <mgba/internal/arm/arm.h>
#include <mgba/internal/gba/gba.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
/* the MCU's FatFs, under other names */
#define GBASD_FFCONF "ffconf_example.h"
#define DIR EP_DIR
#define disk_status ep_disk_status
#define disk_initialize ep_disk_initialize
#define disk_read ep_disk_read
#define disk_write ep_disk_write
#define disk_ioctl ep_disk_ioctl
#define f_open ep_f_open
#define f_close ep_f_close
#define f_read ep_f_read
#define f_write ep_f_write
#define f_lseek ep_f_lseek
#define f_mount ep_f_mount
#define f_stat ep_f_stat
#define f_unlink ep_f_unlink
#define f_mkdir ep_f_mkdir
#define f_opendir ep_f_opendir
#define f_readdir ep_f_readdir
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "../../fatfs/ff.c"
#include "../../fatfs/ffunicode.c"
#pragma GCC diagnostic pop

static struct ARMMemory original_memory;
static struct mCore *model_core;
__attribute__((unused)) static unsigned model_stats, io_irq_overlaps, io_audio_reads;
__attribute__((unused)) static uint64_t io_start, io_total, io_max;
static FILE *image_file;
static uint64_t image_size;
__attribute__((unused)) static unsigned char *sdimage;
__attribute__((unused)) static unsigned sd_reads, sd_writes, read_cmds, multi_cmds, stop_cmds, high_reads, max_lba, sdhc, configured_delay, cmd8_seen;

static void ep_fail(int code, const char *what, uint32_t a) {
  fprintf(stderr, "EDGBA PRO MODEL: %s (%08X, pc %08X)\n", what, a, ((struct ARMCore *)model_core->cpu)->gprs[15]);
  exit(code);
}

/* ---- the card ---- */
static struct ep_sector { uint32_t lba; uint8_t data[512]; } *ep_cow;
static unsigned ep_cow_n, ep_cow_cap, ep_write_errors;
static uint8_t *ep_cow_find(uint32_t lba, int add) {
  for (unsigned i = 0; i < ep_cow_n; i++) if (ep_cow[i].lba == lba) return ep_cow[i].data;
  if (!add) return 0;
  if (ep_cow_n == ep_cow_cap) { ep_cow_cap = ep_cow_cap ? ep_cow_cap * 2 : 64; ep_cow = realloc(ep_cow, ep_cow_cap * sizeof *ep_cow); if (!ep_cow) exit(98); }
  ep_cow[ep_cow_n].lba = lba;
  return ep_cow[ep_cow_n++].data;
}
DSTATUS disk_status(BYTE d) { (void)d; return image_file ? 0 : STA_NOINIT; }
DSTATUS disk_initialize(BYTE d) { return disk_status(d); }
DRESULT disk_read(BYTE d, BYTE *b, LBA_t s, UINT n) {
  (void)d;
  if (((uint64_t)s + n) * 512 > image_size) ep_fail(80, "LBA beyond image", (uint32_t)s);
  if (fseeko(image_file, (off_t)s * 512, SEEK_SET) || fread(b, 512, n, image_file) != n) exit(83);
  if (ep_cow_n) for (UINT i = 0; i < n; i++) { uint8_t *c = ep_cow_find((uint32_t)s + i, 0); if (c) memcpy(b + 512 * i, c, 512); }
  sd_reads += n; read_cmds++;
  return RES_OK;
}
DRESULT disk_write(BYTE d, const BYTE *b, LBA_t s, UINT n) {
  (void)d;
  if (((uint64_t)s + n) * 512 > image_size) ep_fail(80, "LBA beyond image", (uint32_t)s);
  if (getenv("SD_READONLY")) { ep_write_errors++; return RES_ERROR; }
  sd_writes += n;
  if (!getenv("SD_ALLOW_INDEX_WRITES")) { for (UINT i = 0; i < n; i++) memcpy(ep_cow_find((uint32_t)s + i, 1), b + 512 * i, 512); return RES_OK; }
  if (fseeko(image_file, (off_t)s * 512, SEEK_SET) || fwrite(b, 512, n, image_file) != n || fflush(image_file)) exit(82);
  return RES_OK;
}
DRESULT disk_ioctl(BYTE d, BYTE c, void *b) { (void)d; if (c == GET_SECTOR_SIZE) *(WORD *)b = 512; return RES_OK; }

/* ---- cart RAM ---- */
#define EP_RAM 0x2000000u
static uint8_t *ep_ram;
static uint32_t ep_lo = EP_RAM, ep_hi;     /* what the MCU wrote */
static unsigned ep_rom_writes, ep_dma_bytes, ep_dma_runs;
static int ep_in(uint32_t a) { return a >= 0x08000000u + ep_lo && a < 0x08000000u + ep_hi; }
static uint32_t ep_ram_get(uint32_t a, unsigned n) {
  uint32_t v = 0, o = (a - 0x08000000u) & ~(n - 1);
  for (unsigned i = 0; i < n; i++) v |= (uint32_t)ep_ram[o + i] << 8 * i;
  return v;
}
static uint8_t *ep_ram_for(uint32_t at, uint32_t n, int write) {
  if (at >= EP_RAM || n > EP_RAM - at) ep_fail(84, "MCU access outside the cart RAM", at);
  if (write) {
    if (at < model_core->romSize(model_core)) {  /* a 32 MiB image fills the cart: only what it leaves empty (0xFF) may be written */
      const uint8_t *rom = (const uint8_t *)((struct GBA *)model_core->board)->memory.rom;
      for (uint32_t i = 0; i < n; i++) if (rom[at + i] != 0xFF) ep_fail(85, "MCU write into the program", at + i);
    }
    if (at < ep_lo) ep_lo = at;
    if (at + n > ep_hi) ep_hi = at + n;
  }
  return ep_ram + at;
}

/* ---- the MCU ---- */
static uint8_t *ep_in_buf; static unsigned ep_in_n, ep_in_cap;       /* from the GBA, not used yet */
static uint8_t ep_out[70000]; static unsigned ep_out_r, ep_out_w;    /* to the GBA */
static unsigned ep_mode = 0xAA, ep_strobe, ep_status, ep_trace, ep_mounted, ep_reads_done, ep_fail_read, ep_fail_count = 1, ep_fail_change, ep_cut, ep_changes;
static uint64_t ep_busy_until; static unsigned ep_dma_busy, ep_dma_checks;
static FATFS ep_fs; static FIL ep_file; static unsigned ep_open;
static FILINFO *ep_dir; static unsigned ep_dir_n, ep_dir_cap;
static struct { uint32_t src, dst, len; uint8_t st, dt; } ep_x; static unsigned ep_x_on, ep_x_ack;
static uint64_t ep_now(void) { return mTimingGlobalTime(model_core->timing); }
static int ep_busy(void) { if (ep_now() < ep_busy_until) return 1; ep_dma_busy = 0; return 0; }
static void ep_wait(uint64_t cycles, int dma) {
  uint64_t t = ep_now();
  ep_busy_until = (ep_busy_until > t ? ep_busy_until : t) + cycles;
  if (dma) ep_dma_busy = 1;
}
static void ep_send(const void *p, unsigned n) {
  if (ep_out_r == ep_out_w) ep_out_r = ep_out_w = 0;
  if (ep_out_w + n > sizeof ep_out) ep_fail(86, "too much for the FIFO", n);
  memcpy(ep_out + ep_out_w, p, n); ep_out_w += n;
}
static void ep_send8(unsigned v) { uint8_t b = (uint8_t)v; ep_send(&b, 1); }
static unsigned ep_16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t ep_32(const uint8_t *p) { return ep_16(p) | (uint32_t)ep_16(p + 2) << 16; }
static void ep_send_info(const FILINFO *f, unsigned most) {
  uint8_t b[12]; unsigned n = strlen(f->fname);
  if (n > most) n = most;
  ep_send8(0);
  uint32_t s = (uint32_t)f->fsize; b[0] = (uint8_t)s; b[1] = (uint8_t)(s >> 8); b[2] = (uint8_t)(s >> 16); b[3] = (uint8_t)(s >> 24);
  b[4] = (uint8_t)f->fdate; b[5] = (uint8_t)(f->fdate >> 8); b[6] = (uint8_t)f->ftime; b[7] = (uint8_t)(f->ftime >> 8); b[8] = f->fattrib;
  b[9] = (uint8_t)n; b[10] = (uint8_t)(n >> 8);
  ep_send(b, 11); ep_send(f->fname, n);
}
static unsigned ep_open_file(const char *p, unsigned mode) {
  if (ep_open) { f_close(&ep_file); ep_open = 0; }
  FRESULT r = f_open(&ep_file, p, (BYTE)mode);
  ep_open = r == FR_OK;
  return r;
}
static void ep_xfer_run(void) {
  UINT k = 0; FRESULT r = FR_OK;
  ep_x_on = 0;
  if (ep_x.st == 0x12 && ep_x.dt == 0x13) {          /* file -> cart RAM */
    read_cmds++; ep_reads_done++;
    if (ep_fail_read && ep_reads_done >= ep_fail_read && ep_reads_done < ep_fail_read + ep_fail_count) { ep_status = 1; ep_wait(20000, 1); return; }
    if (!ep_open) { ep_status = 9; return; }
    r = f_read(&ep_file, ep_ram_for(ep_x.dst, ep_x.len, 1), ep_x.len, &k);
    if (!r && k != ep_x.len) r = 0x41;               /* asked for more than there is */
    ep_dma_bytes += ep_x.len; ep_dma_runs++;
    ep_wait(20000 + (uint64_t)ep_x.len * 2, 1);      /* 8 MB/s and 1.2 ms */
  } else if (ep_x.st == 0x13 && ep_x.dt == 0x12) {   /* cart RAM -> file */
    if (!ep_open) { ep_status = 9; return; }
    r = f_write(&ep_file, ep_ram_for(ep_x.src, ep_x.len, 0), ep_x.len, &k);
    if (!r && k != ep_x.len) r = FR_DENIED;
    ep_wait(60000 + (uint64_t)ep_x.len * 4, 1);
  } else ep_fail(87, "transfer types", ep_x.st << 8 | ep_x.dt);
  ep_status = r;
}
/* Uses what has arrived; 0: more is needed. */
static unsigned ep_take(unsigned n) { memmove(ep_in_buf, ep_in_buf + n, ep_in_n - n); ep_in_n -= n; return 1; }
static unsigned ep_step(void) {
  const uint8_t *b = ep_in_buf; unsigned n = ep_in_n;
  if (!n) return 0;
  if (ep_x_on) {
    if (!ep_x_ack) {                                 /* the byte that starts the transfer */
      ep_take(1);
      if (ep_x.st == 0x10 || ep_x.st == 0x11) { ep_x_ack = 1; if (ep_x.st == 0x11) ep_send8(0); return 1; }
      ep_xfer_run(); return 1;
    }
    if (ep_x.st == 0x10) {                           /* link -> cart RAM */
      if (n < ep_x.len) return 0;
      memcpy(ep_ram_for(ep_x.dst, ep_x.len, 1), b, ep_x.len);
      ep_wait(2000 + ep_x.len * 16, 1); ep_take(ep_x.len); ep_x_on = 0; ep_status = 0; return 1;
    }
    unsigned k = ep_x.len < 1024 ? ep_x.len : 1024; UINT done = 0;
    if (n < k) return 0;
    FRESULT r = ep_open ? f_write(&ep_file, b, k, &done) : FR_INVALID_OBJECT;
    if (!r && done != k) r = FR_DENIED;
    ep_take(k); ep_x.len -= k; ep_wait(30000, 0); ep_status = r;
    if (r || !ep_x.len) ep_x_on = 0; else ep_send8(0);
    return 1;
  }
  if (b[0] != '+') return ep_take(1);
  if (n < 4) return 0;
  if (b[1] != ('+' ^ 0xff) || b[3] != (b[2] ^ 0xff)) return ep_take(1);
  unsigned c = b[2], opt = 0, at = 4; const uint8_t *a = b + 4; n -= 4;
  char p[2][600]; unsigned strings = 0;
  switch (c) {
  case 0xC5: case 0xC9: case 0xD6: if (n < 1) return 0; opt = a[0]; at++; strings = c == 0xD6 ? 2 : 1; break;
  case 0xD0: case 0xD2: case 0xD3: case 0xD9: case 0xDA: strings = 1; break;
  }
  for (unsigned i = 0; i < strings; i++) {
    if (ep_in_n < at + 2) return 0;
    unsigned l = ep_16(b + at);
    if (l > 512) ep_fail(88, "path length", l);
    if (ep_in_n < at + 2 + l) return 0;
    memcpy(p[i], b + at + 2, l); p[i][l] = 0; at += 2 + l;
    if (p[i][0] == '/') ep_fail(88, "path starts with a slash", c);
  }
  if (ep_trace && c != 0x10) fprintf(stderr, "EDPRO %02X opt %02X %s%s%s\n", c, opt, strings ? p[0] : "", strings > 1 ? " -> " : "", strings > 1 ? p[1] : "");
  if (c != 0x10 && c != 0x14 && c != 0x15 && !image_file) { ep_take(at); ep_status = 3; if (c == 0xD0) ep_send8(3); return 1; }
  if (getenv("SD_READONLY") && ep_fs.wflag) { ep_fs.wflag = 0; ep_fs.winsect = (LBA_t)-1; }   /* a failed write leaves nothing behind */
  if (c >= 0xC0 && !ep_mounted) { ep_mounted = 1; ep_status = f_mount(&ep_fs, "", 1); }
  unsigned fails = 0, cut = 0;
  if (c == 0xD2 || c == 0xD3 || c == 0xD6) {
    ep_changes++;
    fails = ep_fail_change && ep_changes >= ep_fail_change && ep_changes < ep_fail_change + ep_fail_count;
    cut = ep_cut && ep_changes == ep_cut;
    if (c != 0xD6 && cut) { fflush(image_file); exit(77); }
    if (c != 0xD6 && fails) { ep_status = 1; return ep_take(at); }
  }
  switch (c) {
  case 0x10: { uint8_t r[4] = {0x5A, 0, 0x24, (uint8_t)ep_status}; ep_take(at); ep_send(r, 4); return 1; }
  case 0x14: {
    /* RTC (unix seconds, as the runners' GPIO clock) or EDPRO_TIME; neither, or RTC_UNSET: no valid time */
    const char *t = getenv("EDPRO_TIME"), *e = getenv("RTC"); char text[16];
    if ((!t || strlen(t) < 12) && e) { time_t at_ = (time_t)strtoll(e, 0, 0); strftime(text, sizeof text, "%y%m%d%H%M%S", localtime(&at_)); t = text; }
    if (!t || strlen(t) < 12 || getenv("RTC_UNSET")) { ep_take(at); ep_send("\xff\xff\xff\xff\xff\xff", 6); return 1; }
    uint8_t r[6]; for (unsigned i = 0; i < 6; i++) r[i] = (uint8_t)((t[2 * i] - '0') << 4 | (t[2 * i + 1] - '0'));
    unsigned s = (r[5] >> 4) * 10 + (r[5] & 15), m = (r[4] >> 4) * 10 + (r[4] & 15), h = (r[3] >> 4) * 10 + (r[3] & 15);
    s += (unsigned)(ep_now() / 16777216u); m += s / 60; s %= 60; h = (h + m / 60) % 24; m %= 60;
    r[5] = (uint8_t)(s / 10 << 4 | s % 10); r[4] = (uint8_t)(m / 10 << 4 | m % 10); r[3] = (uint8_t)(h / 10 << 4 | h % 10);
    ep_take(at); ep_send(r, 6); return 1; }
  case 0x15: if (n < 6) return 0; if (getenv("EDPRO_TRACE")) fprintf(stderr, "EDPRO clock set %02X%02X%02X %02X%02X%02X\n", a[0], a[1], a[2], a[3], a[4], a[5]); ep_status = 0; return ep_take(at + 6);
  case 0x33:
    if (n < 17) return 0;
    if (a[0] != 0x10) ep_fail(87, "EPO command", a[0]);
    ep_x.src = ep_32(a + 1); ep_x.dst = ep_32(a + 5); ep_x.len = ep_32(a + 9); ep_x.st = a[13]; ep_x.dt = a[14];
    if (ep_x.st == 0x10 && ep_x.len > 1024) ep_fail(87, "link length", ep_x.len);
    if (ep_trace) fprintf(stderr, "EDPRO   %02X:%08X -> %02X:%08X, %u bytes\n", ep_x.st, ep_x.src, ep_x.dt, ep_x.dst, ep_x.len);
    ep_x_on = 1; ep_x_ack = 0; return ep_take(at + 17);
  case 0xC5: {
    DIR d; ep_dir_n = 0;
    ep_status = f_opendir(&d, p[0]);
    while (!ep_status) {
      if (ep_dir_n == ep_dir_cap) { ep_dir_cap = ep_dir_cap ? 2 * ep_dir_cap : 64; ep_dir = realloc(ep_dir, ep_dir_cap * sizeof *ep_dir); if (!ep_dir) exit(98); }
      ep_status = f_readdir(&d, &ep_dir[ep_dir_n]);
      if (!ep_dir[ep_dir_n].fname[0]) break;
      ep_dir_n++;
    }
    ep_wait(20000 + 200 * ep_dir_n, 0); return ep_take(at); }
  case 0xC6: { uint8_t r[2] = {(uint8_t)ep_dir_n, (uint8_t)(ep_dir_n >> 8)}; ep_take(at); ep_send(r, 2); return 1; }
  case 0xC8: {
    if (n < 6) return 0;
    unsigned i = ep_16(a), k = ep_16(a + 2), most = ep_16(a + 4);
    ep_take(at + 6);
    for (; k--; i++) if (i < ep_dir_n) ep_send_info(&ep_dir[i], most); else { ep_send8(4); break; }
    return 1; }
  case 0xC9: ep_status = ep_open_file(p[0], opt); ep_wait(20000, 0); return ep_take(at);
  case 0xCE: ep_status = ep_open ? f_close(&ep_file) : FR_INVALID_OBJECT; ep_open = 0; return ep_take(at);
  case 0xCF: if (n < 4) return 0; ep_status = ep_open ? f_lseek(&ep_file, ep_32(a)) : FR_INVALID_OBJECT; return ep_take(at + 4);
  case 0xD0: { FILINFO f; FRESULT r = f_stat(p[0], &f); ep_take(at); if (r) ep_send8(r); else ep_send_info(&f, 511); return 1; }
  case 0xD2: ep_status = f_mkdir(p[0]); return ep_take(at);
  case 0xD3: ep_status = f_unlink(p[0]); return ep_take(at);
  case 0xD6: {
    static FIL s, d; static uint8_t buf[32768]; UINT k = 0, w = 0; FRESULT r = f_open(&s, p[0], FA_READ);
    if (!r) {
      r = f_open(&d, p[1], (BYTE)opt);
      while (!r) { r = f_read(&s, buf, sizeof buf, &k); if (r || !k) break; if (fails || cut) k /= 2; r = f_write(&d, buf, k, &w); if (cut) { fflush(image_file); exit(77); } if (fails) r = FR_DISK_ERR; if (!r && w != k) r = FR_DENIED; ep_wait(k * 6, 0); }
      if (d.obj.fs) { FRESULT q = f_close(&d); if (!r) r = q; }
      f_close(&s);
    }
    ep_status = r; return ep_take(at); }
  case 0xD9: case 0xDA: {
    FILINFO f; FRESULT r = p[0][0] ? f_stat(p[0], &f) : FR_INVALID_NAME;
    if (!r && !(f.fattrib & AM_DIR) != (c == 0xDA)) r = FR_NO_FILE;
    if (ep_trace && r) fprintf(stderr, "EDPRO   -> error %u\n", r);
    ep_status = r; return ep_take(at); }
  }
  ep_fail(89, "unknown command", c);
  return 0;
}
static void ep_receive(uint8_t v) {
  if (ep_in_n == ep_in_cap) { ep_in_cap = ep_in_cap ? 2 * ep_in_cap : 4096; ep_in_buf = realloc(ep_in_buf, ep_in_cap); if (!ep_in_buf) exit(98); }
  ep_in_buf[ep_in_n++] = v;
  while (ep_step()) {}
}

/* ---- bus ---- */
static void ep_rom_use(uint32_t a) {                 /* while the MCU has the cart RAM */
  if (ep_dma_busy && ep_busy()) ep_fail(90, "ROM read while the MCU uses the cart RAM", a);
}
static int ep_reg(uint32_t a) { return a >= 0x08000080u && a < 0x08000090u && ep_mode != 0xAA; }
static uint32_t ep_reg_read(uint32_t a) {
  uint32_t pc = (uint32_t)((struct ARMCore *)model_core->cpu)->gprs[15];
  if (ep_dma_busy && ep_busy()) { ep_dma_checks++; if (pc >= 0x08000000u) ep_fail(91, "code in ROM while the MCU uses the cart RAM", pc); }
  switch (a & 0xF) {
  case 0: if (ep_out_r == ep_out_w) return 0xff; return ep_out[ep_out_r++];
  case 2: return ep_out_r == ep_out_w || ep_busy() ? 0x80 : 0;
  case 4: ep_strobe ^= 8; return 0xA0 | ep_strobe | (unsigned)ep_busy();
  case 0xE: return ep_mode;
  }
  return 0;
}
static void ep_store16_hook(struct ARMCore *c, uint32_t a, int16_t v, int *cy) {
  if (a >= 0x08000000 && a < 0x0E000000) {
    if (cy) *cy += 5;
    if (a == 0x0800008E) { ep_mode = (uint8_t)v; return; }
    if (ep_reg(a)) { if (a == 0x08000080) ep_receive((uint8_t)v); return; }
    ep_rom_writes++; return;
  }
  original_memory.store16(c, a, v, cy);
}
#define EP_ROM(a) ((a) >= 0x08000000u && (a) < 0x0E000000u)
static uint32_t ep_load16_hook(struct ARMCore *c, uint32_t a, int *cy) {
  if (EP_ROM(a)) { if (ep_reg(a)) { if (cy) *cy += 5; return ep_reg_read(a); } ep_rom_use(a); if (ep_in(a)) return ep_ram_get(a, 2); }
  return original_memory.load16(c, a, cy);
}
static uint32_t ep_load32_hook(struct ARMCore *c, uint32_t a, int *cy) {
  if (EP_ROM(a)) { ep_rom_use(a); if (ep_in(a)) return ep_ram_get(a, 4); }
  return original_memory.load32(c, a, cy);
}
static uint32_t ep_load8_hook(struct ARMCore *c, uint32_t a, int *cy) {
  if (EP_ROM(a)) { ep_rom_use(a); if (ep_in(a)) return ep_ram_get(a, 1); }
  return original_memory.load8(c, a, cy);
}
static void ep_store32_hook(struct ARMCore *c, uint32_t a, int32_t v, int *cy) {
  if (EP_ROM(a)) { ep_rom_writes++; return; }
  original_memory.store32(c, a, v, cy);
}
static void ep_store8_hook(struct ARMCore *c, uint32_t a, int8_t v, int *cy) {
  if (EP_ROM(a)) { ep_rom_writes++; return; }
  original_memory.store8(c, a, v, cy);
}
static uint32_t ep_loadm_hook(struct ARMCore *c, uint32_t a, int mask, enum LSMDirection d, int *cy) {
  if (EP_ROM(a)) {
    ep_rom_use(a);
    if (ep_in(a)) {
      if (d != LSM_IA && d != LSM_IB) ep_fail(97, "LDM direction", a);
      if (d == LSM_IB) a += 4;
      for (int i = 0; i < 16; i++) if (mask & (1 << i)) { c->gprs[i] = (int32_t)ep_ram_get(a, 4); a += 4; }
      return d == LSM_IB ? a - 4 : a;
    }
  }
  return original_memory.loadMultiple(c, a, mask, d, cy);
}
static void model_install(struct mCore *c) {
  model_core = c;
  const char *p = getenv("SD_IMAGE");
  if (p && *p) {
    image_file = fopen(p, getenv("SD_ALLOW_INDEX_WRITES") ? "r+b" : "rb");
    if (!image_file) exit(37);
    fseeko(image_file, 0, SEEK_END); image_size = (uint64_t)ftello(image_file); rewind(image_file);
    sdimage = malloc(1);
  }
  if ((p = getenv("EDPRO_FAIL_READ"))) ep_fail_read = (unsigned)strtoul(p, 0, 0);
  if ((p = getenv("EDPRO_FAIL_CHANGE"))) ep_fail_change = (unsigned)strtoul(p, 0, 0);
  if ((p = getenv("EDPRO_CUT"))) ep_cut = (unsigned)strtoul(p, 0, 0);
  if ((p = getenv("EDPRO_FAIL_COUNT"))) ep_fail_count = (unsigned)strtoul(p, 0, 0);
  ep_trace = getenv("EDPRO_TRACE") != NULL;
  ep_ram = calloc(1, EP_RAM); if (!ep_ram) exit(98);
  struct ARMCore *cpu = c->cpu;
  original_memory = cpu->memory;
  cpu->memory.store16 = ep_store16_hook; cpu->memory.load16 = ep_load16_hook;
  cpu->memory.store32 = ep_store32_hook; cpu->memory.store8 = ep_store8_hook;
  cpu->memory.load32 = ep_load32_hook; cpu->memory.load8 = ep_load8_hook;
  cpu->memory.loadMultiple = ep_loadm_hook;
}
/* One line a test can parse; call at the end of a run. */
__attribute__((unused)) static void ed_report(FILE *f) {
  /* (the fields the tests of the other EverDrive read come first) */
  fprintf(f, "EDGBA cfg=0003 key=0 read_cmds=%u stop_cmds=0 sectors_read=%u sectors_written=%u cfg_writes=0 locked_writes=0 rom_writes=%u "
             "eeprom_window_writes=0 write_errors_sent=%u irq_overlaps=0 mode=%02X dma_runs=%u dma_bytes=%u dma_checks=%u\n",
          read_cmds, sd_reads, sd_writes, ep_rom_writes, ep_write_errors, ep_mode, ep_dma_runs, ep_dma_bytes, ep_dma_checks);
}
#define ed_blocks_read sd_reads   /* (gbamp3's runner) */
#undef DIR
#undef f_open
#undef f_close
#undef f_read
#undef f_write
#undef f_lseek
#undef f_mount
#undef f_stat
#undef f_unlink
#undef f_mkdir
#undef f_opendir
#undef f_readdir
