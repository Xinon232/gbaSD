/* EverDrive GBA Pro for GBA homebrew started from the EverDrive menu.
 *
 * The Pro is not like the other EverDrives (edgba_driver.c): the SD card
 * belongs to a microcontroller (MCU) on the cart, which has a file system of
 * its own and writes saves to the card by itself. A program asks it for
 * files (open, read, write, folders) through a byte FIFO; sectors are not
 * offered. So FatFs is not used on this cart: with GBASD_EVERDRIVE_PRO=1
 * fatfs/ff.c hands its f_ functions to the ones below, which do the same
 * with the MCU's commands. Programs keep calling f_open, f_read, ...
 *
 * The commands and registers are those of gba-pro-pub (edio/everdrive.c) by
 * krikzz, https://github.com/krikzz/gba-pro-pub, MIT License:
 *
 *   Copyright (c) 2025 krikzz
 *
 *   Permission is hereby granted, free of charge, to any person obtaining a
 *   copy of this software and associated documentation files (the
 *   "Software"), to deal in the Software without restriction, including
 *   without limitation the rights to use, copy, modify, merge, publish,
 *   distribute, sublicense, and/or sell copies of the Software, and to permit
 *   persons to whom the Software is furnished to do so, subject to the
 *   following conditions: The above copyright notice and this permission
 *   notice shall be included in all copies or substantial portions of the
 *   Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
 *
 * This file Copyright (C) 2026 halimj, part of gbaSD, GPL-3.0-or-later.
 *
 * How it works:
 *  - Registers: eight halfwords at 0x08000080 (inside the ROM header's logo),
 *    there only while the cart is in a mode with registers.
 *  - The MCU has one open file and one loaded folder at a time. The program's
 *    FIL and DIR objects are numbered; the paths behind the numbers are kept
 *    in spare cart RAM, and the file or folder is opened again when another
 *    one was used in between.
 *  - Reads: the MCU copies up to 32 KB at once from the card into spare cart
 *    RAM (its fast way), and the program's reads are served from there. Four
 *    such pieces are kept. Few, long card reads: also less noise in music.
 *  - While the MCU writes to the cart RAM the ROM must not be read. The code
 *    that waits (run_dma) is in EWRAM; interrupts are off meanwhile unless
 *    ezfo_irq_live says that every handler is in RAM or looks at ezfo_busy
 *    (as for the Omega).
 *  - Every wait is bounded.
 *  - The MCU has no truncate and no rename: a truncated file is written
 *    again, a renamed file is copied and the old one deleted. A renamed
 *    folder: a new folder, then file by file so (move_dir). Free space is
 *    not reported: f_getfree says 32 GB; a full card shows as a failed
 *    write. */
#include <string.h>
#if defined(GBASD_EVERDRIVE_PRO) && GBASD_EVERDRIVE_PRO
#include "ff.h"
#endif
#include "edgba_pro.h"
#include "ezfo_driver.h"

unsigned edpro_on;

#ifdef GBASD_PRO_POLL_FN         /* the app's: void f(void) */
extern void GBASD_PRO_POLL_FN(void);
#define GBASD_PRO_POLL() GBASD_PRO_POLL_FN()
#endif
#ifndef GBASD_PRO_POLL
#define GBASD_PRO_POLL() do { } while (0)  /* called between pieces of a long read or write (a player feeds its sound) */
#endif

#ifdef GBASD_PRO_MOVE_FN         /* the app's: void f(unsigned done, unsigned files), while a folder is renamed */
extern void GBASD_PRO_MOVE_FN(unsigned done, unsigned files);
#define GBASD_PRO_MOVE(d, n) GBASD_PRO_MOVE_FN(d, n)
#else
#define GBASD_PRO_MOVE(d, n) ((void)(d), (void)(n))
#endif

#define R16(a) (*(volatile uint16_t *)(a))
#define FIFODATA R16(0x08000080u)
#define FIFOSTAT R16(0x08000082u)
#define SYSSTAT  R16(0x08000084u)
#define CMODE    R16(0x0800008Eu)
#define FIFO_EMPTY 0x80u        /* FIFOSTAT: nothing for the GBA to read */
#define SYS_BUSY 1u
#define SYS_STROBE 8u           /* SYSSTAT: changes at every read */
#define MODE_REGS 0xABu         /* the game's memory, registers on */
#define REG_WAITCNT R16(0x04000204u)
#define REG_IME R16(0x04000208u)

#define CMD_STATUS  0x10
#define CMD_RTC_GET 0x14
#define CMD_RTC_SET 0x15
#define CMD_EPO     0x33
#define CMD_DIR_LD  0xC5
#define CMD_DIR_SIZE 0xC6
#define CMD_DIR_GET 0xC8
#define CMD_FOPN    0xC9
#define CMD_FCLOSE  0xCE
#define CMD_FPTR    0xCF
#define CMD_FINFO   0xD0
#define CMD_DIR_MK  0xD2
#define CMD_DEL     0xD3
#define CMD_FCP     0xD6
#define CMD_DTEST   0xD9
#define EPO_XFER 0x10
#define EPO_LINK 0x10
#define EPO_LINK_ACK 0x11
#define EPO_FS 0x12
#define EPO_FCI 0x13
#define STATUS_KEY 0x5A
#define ERR_TOUT 0x5C

struct epo { uint32_t src, dst, len; uint8_t src_type, dst_type, zero[2]; };

/* ---- the FIFO ---- */

/* 1: the MCU works on something (0: idle, or the registers are off). */
static unsigned busy(void) {
  unsigned a = SYSSTAT, b = SYSSTAT;
  return (a & SYS_BUSY) && a != b;
}

static void tx(const void *src, unsigned n) {
  const uint8_t *s = (const uint8_t *)src;
  while (n--) FIFODATA = *s++;
}

/* n bytes from the MCU; 0, or ERR_TOUT when it is idle and sends nothing. */
static unsigned rx(void *dst, unsigned n) {
  uint8_t *d = (uint8_t *)dst;
  while (n--) {
    unsigned idle = 0;
    uint32_t all = 0;
    while (FIFOSTAT & FIFO_EMPTY) {
      if (busy()) idle = 0; else idle++;
      if (idle > 20000u || ++all > 0x4000000u) return ERR_TOUT;
    }
    unsigned v = FIFODATA;
    if (dst) *d++ = (uint8_t)v;
  }
  return 0;
}

static void cmd(unsigned c) {
  FIFODATA = '+'; FIFODATA = (uint16_t)('+' ^ 0xff); FIFODATA = (uint16_t)c; FIFODATA = (uint16_t)(c ^ 0xff);
}

/* The result of the last command: 0, or the MCU's error (FatFs' numbers). */
static unsigned status(void) {
  uint8_t r[4];
  cmd(CMD_STATUS);
  if (rx(r, 4)) return ERR_TOUT;
  return r[0] == STATUS_KEY ? r[3] : 0x40;
}

/* Starts a transfer that uses the cart RAM, sends the n bytes it takes from
 * here, and waits until it is done. In EWRAM, with all it calls: the ROM is
 * not there meanwhile. */
static __attribute__((section(".ewram.edpro"), long_call, noinline)) unsigned run_dma(const uint8_t *s, unsigned n) {
  uint32_t left = 0x4000000u;
  FIFODATA = 0;
  while (n--) FIFODATA = *s++;
  for (;;) {
    unsigned a = SYSSTAT, b = SYSSTAT;               /* (as busy()) */
    if (!(a & SYS_BUSY) || a == b) return 0;
    if (!--left) return ERR_TOUT;
  }
}

static void flush(void) {
  unsigned n = 2100;
  FIFODATA = 0; FIFODATA = 0;
  while (!(FIFOSTAT & FIFO_EMPTY) && n--) (void)FIFODATA;
}

static unsigned xfer(const struct epo *e) {
  cmd(CMD_EPO);
  FIFODATA = EPO_XFER;
  tx(e, 16);
  return 0;
}

/* The whole of a transfer between a file, the cart RAM and memory. */
static unsigned transfer(const struct epo *e, const uint8_t *src) {
  unsigned r = 0;
  xfer(e);
  if (e->src_type == EPO_LINK_ACK) {                 /* to a file: 1024 bytes for each byte the MCU sends */
    FIFODATA = 0;
    for (uint32_t left = e->len; left && !r;) {
      unsigned k = left < 1024u ? left : 1024u;
      if (rx(0, 1)) { r = ERR_TOUT; break; }
      tx(src, k);
      src += k; left -= k;
    }
  } else if (e->src_type == EPO_LINK) {              /* to the cart RAM, at most 1024 bytes */
    return run_dma(src, e->len);                     /* (no status: as krikzz's ed_fci_wr) */
  } else r = run_dma(0, 0);
  unsigned s = status();
  return s ? s : r;
}

/* Registers on, slow ROM timing, no interrupts that read ROM. */
static uint32_t begin(void) {
  uint32_t old = REG_WAITCNT | (uint32_t)REG_IME << 16;
  if (!ezfo_irq_live) REG_IME = 0;
  ezfo_busy = 1;                                     /* a handler keeps away from ROM code */
  REG_WAITCNT = (uint16_t)(old & ~0x1Cu);            /* WS0 4/2 */
  CMODE = MODE_REGS;
  return old;
}
static void end(uint32_t old) {
  REG_WAITCNT = (uint16_t)old;
  ezfo_busy = 0;
  if (!ezfo_irq_live) REG_IME = (uint16_t)(old >> 16);
}

/* ---- spare cart RAM ---- */
#define PIECE 0x8000u           /* four pieces of file data, then the paths */
#define PIECES 4u
#define SLOTS 1024u            /* for files, and as many for folders */
#define SLOT_BYTES 256u
#define AREA (PIECES * PIECE + 2 * SLOTS * SLOT_BYTES)
static uint32_t area;           /* its offset in the cart's memory */
#define ROM_AT(o) (0x08000000u + (o))

static unsigned put_ram(uint32_t at, const void *src, unsigned n) {
  struct epo e = {0, at, n, EPO_LINK, EPO_FCI, {0, 0}};
  uint32_t w = begin();
  unsigned r = transfer(&e, (const uint8_t *)src);
  end(w);
  return r;
}

/* ROM ends: Butano's and the plain apps' linker scripts. */
extern const uint8_t __rom_end__[] __attribute__((weak));
extern const uint8_t __rom_end[] __attribute__((weak));

static unsigned find_ram(void) {
  static const uint32_t places[] = {0x1F00000u, 0xF00000u, 0x780000u, 0x380000u};
  uint32_t rom_end = __rom_end ? (uint32_t)(uintptr_t)__rom_end : (uint32_t)(uintptr_t)__rom_end__;
  rom_end = rom_end > 0x08000000u && rom_end < 0x0A000000u ? rom_end - 0x08000000u : 0x1000000u;
  for (unsigned i = 0; i < sizeof places / sizeof *places; i++) {
    if (places[i] < rom_end) break;
    unsigned ok = 1;
    uint16_t head = R16(0x080000A0u);
    for (unsigned k = 0; k < 2 && ok; k++) {         /* two patterns, at both ends */
      uint8_t p[8];
      for (unsigned j = 0; j < 8; j++) p[j] = (uint8_t)((k ? 0xC3u : 0x5Au) + 29u * j);
      put_ram(places[i], p, 8);
      put_ram(places[i] + AREA - 8, p, 8);
      for (unsigned j = 0; j < 8; j++)
        if (*(volatile const uint8_t *)ROM_AT(places[i] + j) != p[j] ||
            *(volatile const uint8_t *)ROM_AT(places[i] + AREA - 8 + j) != p[j]) ok = 0;
    }
    if (ok && R16(0x080000A0u) == head) { area = places[i]; return 1; }
  }
  return 0;
}

/* ---- detection, clock ---- */
unsigned edpro_detect(void) {
  edpro_on = 0;
  /* SuperCard: SDRAM mapped, writes off, so the write below cannot change
   * the ROM image. The other carts ignore a write to the ROM header. */
  R16(0x09FFFFFEu) = 0xA55A; R16(0x09FFFFFEu) = 0xA55A;
  R16(0x09FFFFFEu) = 0x0001; R16(0x09FFFFFEu) = 0x0001;
  uint16_t was = CMODE;
  uint32_t w = begin();
  unsigned same = 0, r;
  for (unsigned i = 0; i < 8; i++) {                 /* SYSSTAT: 0xA in the high half, the strobe turning */
    unsigned a = SYSSTAT, b = SYSSTAT;
    if ((a & 0xf0) != 0xA0 || (b & 0xf0) != 0xA0 || !((a ^ b) & SYS_STROBE)) { same = 1; break; }
  }
  if (same) {
    if (CMODE != was) CMODE = was;                   /* (the header was writable after all) */
    end(w);
    return EDPRO_NONE;
  }
  flush();
  r = status();
  if (r == 0x40 || r == ERR_TOUT) { flush(); r = status(); }
  if (r != 0x40 && r != ERR_TOUT) {                  /* the card: is there a root folder? */
    uint16_t len = 0;
    uint8_t opt = 0;
    cmd(CMD_DIR_LD); tx(&opt, 1); tx(&len, 2);
    r = status();
  }
  end(w);
  if (r || !find_ram()) return EDPRO_NO_CARD;
  edpro_on = 1;
  return EDPRO_READY;
}

unsigned edpro_clock(uint8_t t[7]) {
  uint8_t b[6];                                      /* year, month, day, hour, minute, second */
  uint32_t w = begin();
  cmd(CMD_RTC_GET);
  unsigned r = rx(b, 6);
  end(w);
  if (r) return 1;
  t[0] = b[0]; t[1] = b[1]; t[2] = b[2]; t[3] = 0; t[4] = b[3]; t[5] = b[4]; t[6] = b[5];
  return 0;
}

unsigned edpro_set_clock(const uint8_t t[7]) {
  uint8_t b[6] = {t[0], t[1], t[2], t[4], t[5], t[6]};
  uint32_t w = begin();
  cmd(CMD_RTC_SET);
  tx(b, 6);
  unsigned r = status();
  end(w);
  return r != 0;
}

#if defined(GBASD_EVERDRIVE_PRO) && GBASD_EVERDRIVE_PRO
/* ---- numbered paths ---- */
static FATFS *vol;
static uint16_t next_id[2];     /* 0 files, 1 folders: 1, 2, ...: an object's number; its path is in slot number % SLOTS */
static uint16_t cur_file;       /* the file the MCU has open (0: none) */
static uint8_t cur_dirty;
static uint32_t cur_ptr;
static uint16_t cur_dir, cur_count;   /* the folder the MCU has loaded, its entries */
static struct { uint32_t at; uint16_t id, n_512, age; } piece[PIECES];   /* n_512: bytes / 512, rounded up */
static uint16_t ages;
static char tmp[260];           /* a path being put together; a name from the MCU */

static uint32_t slot_at(unsigned dir, unsigned id) { return area + PIECES * PIECE + (dir * SLOTS + id % SLOTS) * SLOT_BYTES; }
static const char *slot_path(unsigned dir, unsigned id) { return (const char *)ROM_AT(slot_at(dir, id)); }

/* "0:/a/b/" -> "a/b" in tmp. */
static FRESULT take_path(const TCHAR *p) {
  unsigned n = 0;
  if (p[0] == '0' && p[1] == ':') p += 2;
  while (*p == '/' || *p == '\\') p++;
  while (*p) {
    if (n >= SLOT_BYTES - 1) return FR_INVALID_NAME;
    tmp[n++] = *p == '\\' ? '/' : (char)*p;
    p++;
  }
  while (n && tmp[n - 1] == '/') n--;
  tmp[n] = 0;
  return FR_OK;
}

static unsigned new_id(unsigned dir) {               /* the path in tmp gets a number */
  if (!++next_id[dir]) next_id[dir] = 1;
  put_ram(slot_at(dir, next_id[dir]), tmp, strlen(tmp) + 1);
  return next_id[dir];
}

/* Before an object is used: is its path still there? One of long ago gets a new number (tmp is lost). */
static FRESULT keep(unsigned dir, FFOBJID *o) {
  unsigned age = (uint16_t)(next_id[dir] - o->id);
  if (age >= SLOTS - 1) return FR_INVALID_OBJECT;
  if (age > SLOTS / 2) {
    unsigned old = o->id;
    strcpy(tmp, slot_path(dir, old));
    o->id = (WORD)new_id(dir);
    if (dir) { if (cur_dir == old) cur_dir = o->id; }
    else {
      if (cur_file == old) cur_file = o->id;
      for (unsigned i = 0; i < PIECES; i++) if (piece[i].id == old) piece[i].id = o->id;
    }
  }
  return FR_OK;
}

/* A number for the file in tmp, in place of its first cluster: not 0, the same every time. */
static DWORD mark(void) {
  uint32_t h = 2166136261u;
  for (const char *p = tmp; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
  return 2 + (h & 0xFFFFFFu);
}

static FRESULT err_of(unsigned r) { return r <= 19 ? (FRESULT)r : FR_DISK_ERR; }

/* A command with an optional byte before a path (s, then t), and its result. */
static void tx_path(const char *s, const char *t) {
  uint8_t c[256];                                    /* (the path may be in the cart RAM: read before the command starts) */
  uint16_t n = 0;
  while (n < 255 && *s) c[n++] = (uint8_t)*s++;
  while (n < 255 && *t) c[n++] = (uint8_t)*t++;
  tx(&n, 2);
  tx(c, n);
}
static unsigned path_cmd2(unsigned c, int opt, const char *s, const char *t) {
  uint32_t w = begin();
  cmd(c);
  if (opt >= 0) { uint8_t o = (uint8_t)opt; tx(&o, 1); }
  tx_path(s, t);
  unsigned r = status();
  end(w);
  return r;
}
static unsigned path_cmd(unsigned c, int opt, const char *s) { return path_cmd2(c, opt, s, ""); }

static FRESULT close_cur(void) {
  if (!cur_file) return FR_OK;
  cur_file = 0; cur_dirty = 0;
  uint32_t w = begin();
  cmd(CMD_FCLOSE);
  unsigned r = status();
  end(w);
  return err_of(r);
}

static void forget_pieces(void) { for (unsigned i = 0; i < PIECES; i++) piece[i].id = 0; }
/* The card changes: what was read before may be old. */
static void changed(void) { forget_pieces(); cur_dir = 0; }

/* The MCU's open file is fp's, at position ptr. */
static FRESULT to_file(FIL *fp, uint32_t ptr) {
  FRESULT kept = keep(0, &fp->obj);
  if (kept) return kept;
  if (cur_file != fp->obj.id) {
    FRESULT r = close_cur();
    if (r) return r;
    r = err_of(path_cmd(CMD_FOPN, fp->flag & (FA_READ | FA_WRITE), slot_path(0, fp->obj.id)));
    if (r) return r;
    cur_file = fp->obj.id;
    cur_ptr = 0;
  }
  if (cur_ptr != ptr) {
    uint32_t w = begin();
    cmd(CMD_FPTR); tx(&ptr, 4);
    unsigned r = status();
    end(w);
    if (r) { close_cur(); return err_of(r); }
    cur_ptr = ptr;
  }
  return FR_OK;
}

/* n bytes of the open file to / from the cart RAM. */
static unsigned file_ram(uint32_t at, uint32_t n, int to_card) {
  struct epo e = {to_card ? at : 0, to_card ? 0 : at, n, to_card ? EPO_FCI : EPO_FS, to_card ? EPO_FS : EPO_FCI, {0, 0}};
  uint32_t w = begin();
  unsigned r = transfer(&e, 0);
  end(w);
  if (r) close_cur(); else cur_ptr += n;
  return r;
}

static void copy_out(uint8_t *d, const uint8_t *s, unsigned n) {
  if (!(((uintptr_t)d ^ (uintptr_t)s) & 3)) {
    while (n && ((uintptr_t)d & 3)) { *d++ = *s++; n--; }
    const uint32_t *a = (const uint32_t *)(const void *)s;
    uint32_t *b = (uint32_t *)(void *)d;
    for (; n >= 16; n -= 16, a += 4, b += 4) { b[0] = a[0]; b[1] = a[1]; b[2] = a[2]; b[3] = a[3]; }
    for (; n >= 4; n -= 4) *b++ = *a++;
    s = (const uint8_t *)a; d = (uint8_t *)b;
  } else if (!(((uintptr_t)d ^ (uintptr_t)s) & 1)) {
    if (n && ((uintptr_t)d & 1)) { *d++ = *s++; n--; }
    const uint16_t *a = (const uint16_t *)(const void *)s;
    uint16_t *b = (uint16_t *)(void *)d;
    for (; n >= 2; n -= 2) *b++ = *a++;
    s = (const uint8_t *)a; d = (uint8_t *)b;
  }
  while (n--) *d++ = *s++;
}

/* ---- FatFs' functions (ff.c calls these on the Pro) ---- */

/* The volume as the programs see it: a FAT16 drive with nothing behind it.
 * (gbamp3's folder reader takes any FAT16 root as a list it can index:
 * DIR.dptr / 32 is the entry's number here too.) */
void edpro_mount(FATFS *fs) {
  vol = fs;
  fs->fs_type = FS_FAT16;
  fs->csize = 64;
  fs->n_fatent = 0x1000002u;
  fs->free_clst = 0x100000u;                         /* 32 GB */
  fs->last_clst = 2;
  fs->winsect = (LBA_t)0 - 1;
  fs->wflag = 0;
  changed();
  close_cur();
}

FRESULT edpro_f_open(FIL *fp, const TCHAR *path, BYTE mode) {
  if (!fp) return FR_INVALID_OBJECT;
  fp->obj.fs = 0;
  FRESULT r = take_path(path);
  if (r) return r;
  if (!tmp[0]) return FR_INVALID_NAME;
  if ((r = close_cur())) return r;
  if (mode & (FA_CREATE_ALWAYS | FA_CREATE_NEW | FA_OPEN_ALWAYS)) changed();
  memset(fp, 0, sizeof *fp);
  uint32_t size = 0;
  if (!(mode & (FA_CREATE_ALWAYS | FA_CREATE_NEW))) {   /* its length first (a folder is not opened) */
    FILINFO fi;
    r = edpro_f_stat(path, &fi);
    if (r == FR_OK) {
      if (fi.fattrib & AM_DIR) return FR_NO_FILE;
      size = (uint32_t)fi.fsize;
    } else if (r != FR_NO_FILE || !(mode & FA_OPEN_ALWAYS)) return r;
    take_path(path);
  }
  unsigned id = new_id(0);
  r = err_of(path_cmd(CMD_FOPN, mode & 0x1F, slot_path(0, id)));
  if (r) return r;
  cur_file = (uint16_t)id;
  cur_ptr = 0;
  cur_dirty = (mode & (FA_CREATE_ALWAYS | FA_CREATE_NEW | FA_OPEN_ALWAYS)) != 0;
  fp->obj.fs = vol;
  fp->obj.id = (WORD)id;
  fp->obj.sclust = mark();
  fp->obj.objsize = size;
  fp->flag = mode & (FA_READ | FA_WRITE);
  fp->fptr = (mode & 0x30) == FA_OPEN_APPEND ? size : 0;
  return FR_OK;
}

FRESULT edpro_f_read(FIL *fp, void *buff, UINT btr, UINT *br) {
  uint8_t *d = (uint8_t *)buff;
  *br = 0;
  if (!fp || !fp->obj.fs) return FR_INVALID_OBJECT;
  if (fp->err) return (FRESULT)fp->err;
  if (!(fp->flag & FA_READ)) return FR_DENIED;
  uint32_t size = (uint32_t)fp->obj.objsize;
  if (fp->fptr >= size) return FR_OK;
  if (btr > size - (uint32_t)fp->fptr) btr = (UINT)(size - (uint32_t)fp->fptr);
  while (btr) {
    uint32_t at = (uint32_t)fp->fptr;
    unsigned i, old = 0;
    for (i = 0; i < PIECES; i++) {
      if (piece[i].id == fp->obj.id && at >= piece[i].at && at - piece[i].at < piece[i].n_512 * 512u) break;
      if (!piece[i].id) old = i;
      else if (piece[old].id && (uint16_t)(ages - piece[i].age) > (uint16_t)(ages - piece[old].age)) old = i;
    }
    if (i == PIECES) {
      i = old;
      uint32_t from = at & ~511u, n = size - from < PIECE ? size - from : PIECE;
      piece[i].id = 0;
      FRESULT r = to_file(fp, from);
      GBASD_PRO_POLL();
      if (!r && file_ram(area + i * PIECE, n, 0)) {  /* once more, from a new open */
        r = to_file(fp, from);
        if (!r) r = err_of(file_ram(area + i * PIECE, n, 0));
      }
      GBASD_PRO_POLL();
      if (r) { fp->err = (BYTE)r; return r; }
      piece[i].at = from; piece[i].id = fp->obj.id; piece[i].n_512 = (uint16_t)((n + 511) / 512);
    }
    piece[i].age = ++ages;
    uint32_t o = at - piece[i].at, k = piece[i].n_512 * 512u - o;
    if (k > btr) k = btr;
    if (k > 8192u) k = 8192u;
    copy_out(d, (const uint8_t *)ROM_AT(area + i * PIECE + o), k);
    d += k; btr -= k; *br += k; fp->fptr += k;
    if (btr) GBASD_PRO_POLL();
  }
  return FR_OK;
}

FRESULT edpro_f_write(FIL *fp, const void *buff, UINT btw, UINT *bw) {
  const uint8_t *s = (const uint8_t *)buff;
  *bw = 0;
  if (!fp || !fp->obj.fs) return FR_INVALID_OBJECT;
  if (fp->err) return (FRESULT)fp->err;
  if (!(fp->flag & FA_WRITE)) return FR_DENIED;
  if (btw) changed();
  while (btw) {
    unsigned k = btw < 4096u ? btw : 4096u;
    uint8_t bounce[4];
    FRESULT r = to_file(fp, (uint32_t)fp->fptr);
    if (!r) {
      struct epo e = {0, 0, k, EPO_LINK_ACK, EPO_FS, {0, 0}};
      const uint8_t *p = s;
      if ((uint32_t)(uintptr_t)s >= 0x08000000u && (uint32_t)(uintptr_t)s < 0x0E000000u) {   /* from ROM: not while the MCU works */
        k = k < 4 ? k : 4; e.len = k; memcpy(bounce, s, k); p = bounce;
      }
      cur_dirty = 1;
      uint32_t w = begin();
      r = err_of(transfer(&e, p));
      end(w);
    }
    if (r) { close_cur(); fp->err = (BYTE)r; return r; }
    cur_ptr += k;
    fp->fptr += k; s += k; btw -= k; *bw += k;
    if (fp->fptr > fp->obj.objsize) fp->obj.objsize = fp->fptr;
    GBASD_PRO_POLL();
  }
  return FR_OK;
}

FRESULT edpro_f_sync(FIL *fp) {                      /* closing writes everything; it is opened again when needed */
  if (!fp || !fp->obj.fs) return FR_INVALID_OBJECT;
  return cur_file == fp->obj.id && cur_dirty ? close_cur() : FR_OK;
}

FRESULT edpro_f_close(FIL *fp) {
  FRESULT r = edpro_f_sync(fp);
  if (r != FR_INVALID_OBJECT) {
    if (cur_file == fp->obj.id) r = close_cur();
    fp->obj.fs = 0;
  }
  return r;
}

FRESULT edpro_f_lseek(FIL *fp, FSIZE_t ofs) {
  if (!fp || !fp->obj.fs) return FR_INVALID_OBJECT;
  if (fp->err) return (FRESULT)fp->err;
#if FF_USE_FASTSEEK
  if (ofs == CREATE_LINKMAP) return fp->cltbl ? FR_OK : FR_INVALID_PARAMETER;   /* (every seek is fast here) */
#endif
  if (ofs > fp->obj.objsize) {
    if (!(fp->flag & FA_WRITE)) ofs = fp->obj.objsize;
    else {                                           /* the file grows, as with FatFs */
      changed();
      FRESULT r = to_file(fp, (uint32_t)ofs);
      if (r) { fp->err = (BYTE)r; return r; }
      cur_dirty = 1;
      fp->obj.objsize = ofs;
    }
  }
  fp->fptr = ofs;
  return FR_OK;
}

/* info of tmp's path. The MCU sends a result, then 9 bytes and the name. */
static FRESULT rx_info(FILINFO *fi, unsigned give_name) {
  uint8_t r = 0, b[9];
  uint16_t n = 0;
  if (rx(&r, 1)) return FR_DISK_ERR;
  if (r) return err_of(r);
  if (rx(b, 9) || rx(&n, 2)) return FR_DISK_ERR;
  unsigned k = n < sizeof tmp ? n : sizeof tmp - 1;
  if (rx(tmp, k)) return FR_DISK_ERR;
  if (n > k) rx(0, n - k);
  tmp[k] = 0;
  if (fi) {
    memset(fi, 0, sizeof *fi);
    fi->fsize = (FSIZE_t)(b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24);
    fi->fdate = (WORD)(b[4] | b[5] << 8);
    fi->ftime = (WORD)(b[6] | b[7] << 8);
    fi->fattrib = b[8] & 0x3F;
    if (give_name) {
      if (k > sizeof fi->fname / sizeof *fi->fname - 1) k = sizeof fi->fname / sizeof *fi->fname - 1;
      memcpy(fi->fname, tmp, k);
      fi->fname[k] = 0;
    }
  }
  return FR_OK;
}

FRESULT edpro_f_stat(const TCHAR *path, FILINFO *fi) {
  FRESULT r = take_path(path);
  if (r) return r;
  if (!tmp[0]) return FR_INVALID_NAME;
  if ((r = edpro_f_flush())) return r;
  uint32_t w = begin();
  cmd(CMD_FINFO);
  tx_path(tmp, "");
  r = rx_info(fi, 1);
  end(w);
  return r;
}

/* What was written is on the card (another command may look at it). */
FRESULT edpro_f_flush(void) { return cur_dirty ? close_cur() : FR_OK; }

/* ---- folders: DIR.obj.id is the number of its path, DIR.dptr / 32 the next entry ---- */
static FRESULT open_dir(DIR *dp) {                   /* the folder in tmp */
  memset(dp, 0, sizeof *dp);
  FRESULT r = edpro_f_flush();
  if (r) return r;
  unsigned root = !tmp[0], id = new_id(1);
  if (!root && (r = err_of(path_cmd(CMD_DTEST, -1, slot_path(1, id))))) return r == FR_NO_FILE ? FR_NO_PATH : r;
  dp->obj.fs = vol;
  dp->obj.id = (WORD)id;
  return FR_OK;
}

FRESULT edpro_f_opendir(DIR *dp, const TCHAR *path) {
  if (!dp) return FR_INVALID_OBJECT;
  FRESULT r = take_path(path);
  return r ? r : open_dir(dp);
}

/* The MCU loads the folder s + t; its entries: cur_count. */
static FRESULT load(const char *s, const char *t) {
  FRESULT r = err_of(path_cmd2(CMD_DIR_LD, 0, s, t));
  if (r) return r;
  uint32_t w = begin();
  cmd(CMD_DIR_SIZE);
  unsigned bad = rx(&cur_count, 2);
  end(w);
  return bad ? FR_DISK_ERR : FR_OK;
}

static FRESULT load_dir(DIR *dp) {
  FRESULT r = keep(1, &dp->obj);
  if (r) return r;
  unsigned id = dp->obj.id;
  if (cur_dir == id) return FR_OK;
  if ((r = edpro_f_flush())) return r;
  cur_dir = 0;
  if ((r = load(slot_path(1, id), ""))) return r;
  cur_dir = (uint16_t)id;
  return FR_OK;
}

static FRESULT dir_entry(unsigned i, FILINFO *fi) {  /* entry i of the loaded folder; its name also in tmp */
  uint16_t q[3] = {(uint16_t)i, 1, 255};
  uint32_t w = begin();
  cmd(CMD_DIR_GET);
  tx(q, 6);
  FRESULT r = rx_info(fi, 1);
  end(w);
  return r;
}

FRESULT edpro_f_readdir(DIR *dp, FILINFO *fi) {
  if (!dp || !dp->obj.fs) return FR_INVALID_OBJECT;
  if (!fi) { dp->dptr = 0; return FR_OK; }
  FRESULT r = load_dir(dp);
  if (r) return r;
  for (;;) {
    unsigned i = dp->dptr / 32;
    if (i >= cur_count) { memset(fi, 0, sizeof *fi); dp->sect = 0; return FR_OK; }
    r = dir_entry(i, fi);
    if (r) return r;
    dp->dptr += 32;
    dp->sect = 1;
    if (fi->fname[0] == '.' && (!fi->fname[1] || (fi->fname[1] == '.' && !fi->fname[2]))) continue;
#if GBASD_FF_OPEN_ENTRY
    fi->fclust = i + 2;                              /* (edpro_f_open_entry) */
#endif
    return FR_OK;
  }
}

FRESULT edpro_f_closedir(DIR *dp) {
  if (!dp || !dp->obj.fs) return FR_INVALID_OBJECT;
  dp->obj.fs = 0;
  return FR_OK;
}

#if GBASD_FF_OPEN_ENTRY
/* tmp = the folder's path / the name of its entry. */
static FRESULT entry_path(const DIR *parent, const FILINFO *fno, FILINFO *fi) {
  if (!parent || !fno || !parent->obj.fs || fno->fclust < 2) return FR_INVALID_OBJECT;
  FRESULT r = load_dir((DIR *)(uintptr_t)parent);
  if (r) return r;
  if (fno->fclust - 2 >= cur_count) return FR_NO_FILE;
  r = dir_entry(fno->fclust - 2, fi);
  if (r) return r;
  const char *d = slot_path(1, parent->obj.id);
  unsigned n = strlen(d), k = strlen(tmp);
  if (n) {
    if (n + 1 + k >= SLOT_BYTES) return FR_INVALID_NAME;
    memmove(tmp + n + 1, tmp, k + 1);
    memcpy(tmp, d, n);
    tmp[n] = '/';
  }
  return FR_OK;
}

FRESULT edpro_f_open_entry(FIL *fp, const DIR *parent, const FILINFO *fno) {
  FILINFO fi;
  if (!fp) return FR_INVALID_OBJECT;
  FRESULT r = entry_path(parent, fno, &fi);
  if (r) return r;
  if (fi.fattrib & AM_DIR) return FR_INVALID_OBJECT;
  memset(fp, 0, sizeof *fp);
  unsigned id = new_id(0);
  fp->obj.fs = vol;
  fp->obj.id = (WORD)id;
  fp->obj.sclust = mark();
  fp->obj.objsize = fi.fsize;
  fp->flag = FA_READ;
  return FR_OK;                                      /* (opened at the first read) */
}

FRESULT edpro_f_opendir_entry(DIR *dp, const DIR *parent, const FILINFO *fno) {
  FILINFO fi;
  if (!dp) return FR_INVALID_OBJECT;
  FRESULT r = entry_path(parent, fno, &fi);
  if (r) return r;
  if (!(fi.fattrib & AM_DIR)) return FR_INVALID_OBJECT;
  return open_dir(dp);
}
#endif

/* ---- changes ---- */
FRESULT edpro_f_unlink(const TCHAR *path) {
  FRESULT r = take_path(path);
  if (r) return r;
  if (!tmp[0]) return FR_INVALID_NAME;
  if ((r = close_cur())) return r;
  changed();
  return err_of(path_cmd(CMD_DEL, -1, tmp));
}

FRESULT edpro_f_mkdir(const TCHAR *path) {
  FRESULT r = take_path(path);
  if (r) return r;
  if (!tmp[0]) return FR_EXIST;
  if ((r = close_cur())) return r;
  changed();
  return err_of(path_cmd(CMD_DIR_MK, -1, tmp));
}

/* The file from + t is copied to to + t. */
static FRESULT copy_cmd(const char *from, const char *to, const char *t, unsigned mode) {
  uint32_t w = begin();
  cmd(CMD_FCP);
  FIFODATA = (uint16_t)mode;
  tx_path(from, t);
  tx_path(to, t);
  unsigned r = status();
  end(w);
  return err_of(r);
}

/* The file from + t becomes to + t: copied, then the old one deleted. */
static FRESULT move_path(const char *from, const char *to, const char *t) {
  FRESULT r = copy_cmd(from, to, t, FA_WRITE | FA_CREATE_NEW);
  if (r) {
    if (r != FR_EXIST) path_cmd2(CMD_DEL, -1, to, t);   /* half a copy */
    return r;
  }
  return err_of(path_cmd2(CMD_DEL, -1, from, t));
}
/* from, to: numbers of paths. */
static FRESULT move_file(unsigned from, unsigned to) { return move_path(slot_path(0, from), slot_path(0, to), ""); }

/* ---- a folder's new name ----
 * The MCU cannot rename: the new folder is made and the files go there one
 * by one, each deleted only after its copy is complete. So the card needs
 * room for the largest file only, and a power cut loses nothing (the files
 * are then in both folders).
 *  LOOK: nothing is changed; the files are counted, and what would stop the
 *        move halfway is found: paths too long, folders too deep, write
 *        protection.
 *  MOVE: from -> to.
 *  BACK: after an error, what MOVE did is undone; what cannot be moved
 *        stays where it is. */
#define MOVE_DEPTH 16u
enum { LOOK, MOVE, BACK };
static FRESULT walk_dir(const char *from, const char *to, unsigned what, unsigned *files) {
  char t[SLOT_BYTES];                                /* where it is, below from and to: "", "/a", "/a/b" */
  uint16_t at[MOVE_DEPTH];                           /* the next entry of each folder (moved ones are gone) */
  unsigned depth = 0, n = 0, done = 0, room = strlen(from), k = strlen(to);
  FRESULT r;
  room = SLOT_BYTES - (room > k ? room : k);
  t[0] = 0; at[0] = 0;
  if (what != LOOK && (r = err_of(path_cmd(CMD_DIR_MK, -1, to))) && !(what == BACK && r == FR_EXIST)) return r;
  for (unsigned fresh = 1;;) {
    FILINFO fi;
    if (fresh && (r = load(from, t))) return r;
    fresh = what != LOOK;
    if (at[depth] >= cur_count) {                    /* the folder's end */
      unsigned gone = what != LOOK && !path_cmd2(CMD_DEL, -1, from, t);   /* (it stays when something is left in it) */
      if (!depth) break;
      while (t[--n] != '/') { }
      t[n] = 0;
      if (!gone) at[depth - 1]++;
      depth--; fresh = 1;
      continue;
    }
    if ((r = dir_entry(at[depth], &fi))) return r;   /* its name: tmp */
    if (tmp[0] == '.' && (!tmp[1] || (tmp[1] == '.' && !tmp[2]))) { at[depth]++; continue; }
    k = strlen(tmp);
    if (n + 1 + k >= room) return FR_INVALID_NAME;
    if (what == LOOK && (fi.fattrib & AM_RDO)) return FR_WRITE_PROTECTED;
    t[n] = '/';
    memcpy(t + n + 1, tmp, k + 1);
    if (fi.fattrib & AM_DIR) {
      if (depth + 1 >= MOVE_DEPTH) return FR_INVALID_NAME;
      if (what != LOOK && (r = err_of(path_cmd2(CMD_DIR_MK, -1, to, t))) && !(what == BACK && r == FR_EXIST)) return r;
      n += 1 + k;
      at[++depth] = 0; fresh = 1;
      continue;
    }
    if (what == LOOK) { ++*files; at[depth]++; }
    else {
      if (what == MOVE) GBASD_PRO_MOVE(done, *files);
      r = move_path(from, to, t);
      if (r && what == MOVE) return r;
      if (r) at[depth]++;
      done++;
    }
    t[n] = 0;
  }
  return FR_OK;
}

/* from, to: numbers of folders' paths. */
static FRESULT move_dir(unsigned from, unsigned to) {
  const char *a = slot_path(1, from), *b = slot_path(1, to);
  unsigned files = 0;
  FRESULT r = err_of(path_cmd(CMD_DTEST, -1, b));    /* (made below: must not be there) */
  if (!r) return FR_EXIST;
  if ((r = walk_dir(a, b, LOOK, &files))) return r;
  if ((r = walk_dir(a, b, MOVE, &files)) && r != FR_EXIST) walk_dir(b, a, BACK, &files);
  return r;
}

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

FRESULT edpro_f_rename(const TCHAR *from, const TCHAR *to) {
  FILINFO fi;
  FRESULT r = edpro_f_stat(from, &fi);
  if (r) return r;
  unsigned dir = (fi.fattrib & AM_DIR) != 0;
  FRESULT (*move)(unsigned, unsigned) = dir ? move_dir : move_file;
  if (dir && (fi.fattrib & AM_RDO)) return FR_WRITE_PROTECTED;
  if ((r = close_cur())) return r;
  changed();
  take_path(from);
  unsigned a = new_id(dir);
  if ((r = take_path(to))) return r;
  if (!tmp[0]) return FR_INVALID_NAME;
  unsigned b = new_id(dir), i = 0;
  const char *p = slot_path(dir, a);
  while (p[i] && lower(p[i]) == lower(tmp[i])) i++;
  if (dir && !p[i] && tmp[i] == '/') return FR_INVALID_NAME;   /* into itself */
  if (p[i] || tmp[i]) return move(a, b);
  if (!strcmp(p, tmp)) return FR_OK;
  /* only capitals change: through another name */
  unsigned n = strlen(tmp);
  if (n + 5 >= SLOT_BYTES) return FR_INVALID_NAME;
  memcpy(tmp + n, ".ren", 5);
  unsigned c = new_id(dir);
  if ((r = move(a, c))) return r;
  if ((r = move(c, b))) move(c, a);
  return r;
}

/* The file ends at fptr: written again from its start. */
FRESULT edpro_f_truncate(FIL *fp) {
  if (!fp || !fp->obj.fs) return FR_INVALID_OBJECT;
  if (fp->err) return (FRESULT)fp->err;
  if (!(fp->flag & FA_WRITE)) return FR_DENIED;
  uint32_t n = (uint32_t)fp->fptr, at;
  if (n >= fp->obj.objsize) return FR_OK;
  changed();
  FRESULT r = keep(0, &fp->obj);
  if (r) return r;
  unsigned id = fp->obj.id, other = 0;
  if (n > PIECES * PIECE) {                          /* a long one goes into a new file first */
    unsigned k = strlen(slot_path(0, id));
    if (k + 5 >= SLOT_BYTES) return FR_INVALID_NAME;
    memcpy(tmp, slot_path(0, id), k);
    memcpy(tmp + k, ".cut", 5);
    other = new_id(0);
    r = close_cur();
    if (!r) r = err_of(path_cmd(CMD_FOPN, FA_WRITE | FA_CREATE_ALWAYS, slot_path(0, other)));
    if (!r) r = close_cur();
    FIL o;
    memset(&o, 0, sizeof o);
    o.obj.id = (WORD)other;
    o.flag = FA_WRITE;
    for (at = 0; !r && at < n;) {
      uint32_t k2 = n - at < PIECES * PIECE ? n - at : PIECES * PIECE;
      r = to_file(fp, at);
      if (!r) r = err_of(file_ram(area, k2, 0));
      if (!r) r = to_file(&o, at);
      if (!r) r = err_of(file_ram(area, k2, 1));
      GBASD_PRO_POLL();
      at += k2;
    }
    if (!r) r = close_cur();
    if (!r) r = copy_cmd(slot_path(0, other), slot_path(0, id), "", FA_WRITE | FA_CREATE_ALWAYS);
    if (!r) path_cmd(CMD_DEL, -1, slot_path(0, other));   /* (on an error the copy stays) */
  } else {
    if (n) {
      r = to_file(fp, 0);
      if (!r) r = err_of(file_ram(area, n, 0));
    }
    if (!r) r = close_cur();
    if (!r) {
      r = err_of(path_cmd(CMD_FOPN, FA_READ | FA_WRITE | FA_CREATE_ALWAYS, slot_path(0, id)));
      if (!r) { cur_file = (uint16_t)id; cur_ptr = 0; cur_dirty = 1; }
    }
    if (!r && n) r = err_of(file_ram(area, n, 1));
    if (!r) r = close_cur();
  }
  if (r) { fp->err = (BYTE)r; return r; }
  fp->obj.objsize = n;
  return FR_OK;
}
#endif
