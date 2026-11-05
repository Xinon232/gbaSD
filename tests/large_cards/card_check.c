/* The large-card check, the same code on the host (host_card.c: gbaSD's
 * SuperCard driver on a scripted card) and on the GBA (rom_main.c: cart_io
 * on the emulator's cart models). Through FatFs and gbaSD's diskio.c it:
 * mounts the card, prints its geometry; with CARD_CHECK_HINT (the default)
 * calls gbasd_alloc_hint(&fs, "/LARGE") (fatfs/alloc_hint.c); makes the first
 * allocation after the mount (a new 1-byte file, synced, then deleted) and
 * prints what it read and how long it took; prints free space, lists /LARGE, reads
 * every file card.py's standard tree put there (at the far end of the card)
 * and checks their bytes, writes a new file (more than two clusters, so the
 * write crosses cluster boundaries; on a card made with the filler kept it
 * lands near the end), moves and renames it into /LARGE/SUB, deletes
 * /LARGE/DEL.BIN, unmounts, mounts again and checks it all once more.
 * Output lines (card.py parses them):
 *   mount fs=F cluster=B clusters=N data_lba=N
 *   hint set=0|1 sectors=N calls=N ms=N cluster=N    (with CARD_CHECK_HINT)
 *   first sectors=N calls=N ms=N lba=N     the first allocation: sectors read, read calls
 *   mkdir wsectors=N wcalls=N ms=N         a new folder (/LARGE/NEWDIR, then deleted): sectors
 *                                          written, write calls (dir_clear zeroes its cluster)
 *   free clusters=N
 *   ls D|F SIZE NAME
 *   lba NAME N             first sector of a file's data
 *   RESULT PASS | RESULT FAIL <what>
 * gbaSD, GPL-3.0-or-later. */
#include <stdio.h>
#include <string.h>
#include "ff.h"
#include "alloc_hint.h"
#include "card_check.h"

#ifndef CARD_CHECK_HINT
#define CARD_CHECK_HINT 1
#endif

#define HELLO "/LARGE/HELLO.TXT"
#define LONGNAME "/LARGE/Long file name at the far end of the card.txt"
#define DATA "/LARGE/SUB/DATA.BIN"
#define DEL "/LARGE/DEL.BIN"
#define NEWF "/LARGE/NEW.TXT"
#define MOVED "/LARGE/SUB/Written near the end.txt"
#define FIRST "/LARGE/FIRST.BIN"
#define NEWDIR "/LARGE/NEWDIR"
#define DATA_SIZE 300000u
static const char hello_text[] = "Hello from the far end of the card.\n";
static const char long_text[] = "A long name, read from a high LBA.\n";

static FATFS fs;
static FIL f;
static DIR d;
static FILINFO fi;
static unsigned char buf[4096];
static void (*say)(const char *);
static char line[320];

#define OUT(...) do { snprintf(line, sizeof line, __VA_ARGS__); say(line); } while (0)
#define CHECK(c, ...) do { if (!(c)) { OUT("RESULT FAIL " __VA_ARGS__); return 1; } } while (0)

unsigned char card_data_byte(unsigned long i) { return (unsigned char)(i * 131u + (i >> 9) + 7u); }
static unsigned char new_byte(unsigned long i) { return (unsigned char)(i * 29u + (i >> 11) * 3u + 1u); }

static unsigned long long lba_of(DWORD clst) { return clst >= 2 ? (unsigned long long)fs.database + (unsigned long long)(clst - 2) * fs.csize : 0; }

static int read_text(const char *path, const char *want) {
  UINT got;
  FRESULT r = f_open(&f, path, FA_READ);
  CHECK(r == FR_OK, "open %s %d", path, (int)r);
  OUT("lba %s %llu", path, lba_of(f.obj.sclust));
  r = f_read(&f, buf, sizeof buf, &got);
  f_close(&f);
  CHECK(r == FR_OK && got == strlen(want) && !memcmp(buf, want, got), "read %s %d %u", path, (int)r, got);
  return 0;
}

/* The whole file in odd-sized pieces, then a seek near its end. */
static int read_pattern(const char *path, unsigned long size, unsigned char (*byte)(unsigned long)) {
  UINT got;
  FRESULT r = f_open(&f, path, FA_READ);
  CHECK(r == FR_OK, "open %s %d", path, (int)r);
  OUT("lba %s %llu", path, lba_of(f.obj.sclust));
  CHECK(f_size(&f) == size, "size %s %lu", path, (unsigned long)f_size(&f));
  unsigned long at = 0;
  for (;;) {
    r = f_read(&f, buf, 3001, &got);
    CHECK(r == FR_OK, "read %s %d", path, (int)r);
    if (!got) break;
    for (UINT i = 0; i < got; i++) CHECK(buf[i] == byte(at + i), "data %s at %lu", path, at + i);
    at += got;
  }
  CHECK(at == size, "short read %s %lu", path, at);
  r = f_lseek(&f, size - 700);
  CHECK(r == FR_OK, "seek %s %d", path, (int)r);
  r = f_read(&f, buf, 1000, &got);
  CHECK(r == FR_OK && got == 700, "tail read %s %d %u", path, (int)r, got);
  for (UINT i = 0; i < got; i++) CHECK(buf[i] == byte(size - 700 + i), "tail data %s", path);
  f_close(&f);
  return 0;
}

static int list(const char *path) {
  FRESULT r = f_opendir(&d, path);
  CHECK(r == FR_OK, "opendir %s %d", path, (int)r);
  while ((r = f_readdir(&d, &fi)) == FR_OK && fi.fname[0])
    OUT("ls %c %lu %s", fi.fattrib & AM_DIR ? 'D' : 'F', (unsigned long)fi.fsize, fi.fname);
  f_closedir(&d);
  CHECK(r == FR_OK, "readdir %s %d", path, (int)r);
  return 0;
}

static int mount(void) {
  FRESULT r = f_mount(&fs, "", 1);
  CHECK(r == FR_OK, "mount %d", (int)r);
  OUT("mount fs=%s cluster=%lu clusters=%lu data_lba=%llu", fs.fs_type == FS_EXFAT ? "exfat" : fs.fs_type == FS_FAT32 ? "fat32" : "fat",
      (unsigned long)fs.csize * 512ul, (unsigned long)(fs.n_fatent - 2), (unsigned long long)fs.database);
  return 0;
}

static int check_files(int after) {
  if (list("/LARGE") || list("/LARGE/SUB")) return 1;
  if (read_text(HELLO, hello_text) || read_text(LONGNAME, long_text)) return 1;
  if (read_pattern(DATA, DATA_SIZE, card_data_byte)) return 1;
  if (after) {
    CHECK(f_stat(DEL, &fi) == FR_NO_FILE, "%s still there", DEL);
    CHECK(f_stat(NEWF, &fi) == FR_NO_FILE, "%s still there", NEWF);
    return read_pattern(MOVED, 2ul * fs.csize * 512ul + 1234ul, new_byte);
  }
  return 0;
}

/* The first allocation after the mount (what an app's first save does): a new
   file with one byte, synced; then it is deleted again. */
static int first_alloc(void) {
  unsigned long s0, c0, t0;
  FRESULT r;
  UINT w;
#if CARD_CHECK_HINT
  s0 = card_check_sectors; c0 = card_check_calls; t0 = card_check_ms();
  int h = gbasd_alloc_hint(&fs, "/LARGE");
  CHECK(h >= 0, "alloc_hint %d", h);
  OUT("hint set=%d sectors=%lu calls=%lu ms=%lu cluster=%lu", h, card_check_sectors - s0, card_check_calls - c0,
      card_check_ms() - t0, (unsigned long)fs.last_clst);
#endif
  s0 = card_check_sectors; c0 = card_check_calls; t0 = card_check_ms();
  r = f_open(&f, FIRST, FA_WRITE | FA_CREATE_ALWAYS);
  CHECK(r == FR_OK, "create %s %d", FIRST, (int)r);
  r = f_write(&f, "1", 1, &w);
  CHECK(r == FR_OK && w == 1, "write %s %d", FIRST, (int)r);
  r = f_sync(&f);
  CHECK(r == FR_OK, "sync %s %d", FIRST, (int)r);
  OUT("first sectors=%lu calls=%lu ms=%lu lba=%llu", card_check_sectors - s0, card_check_calls - c0, card_check_ms() - t0,
      lba_of(f.obj.sclust));
  r = f_close(&f);
  CHECK(r == FR_OK, "close %s %d", FIRST, (int)r);
  r = f_unlink(FIRST);
  CHECK(r == FR_OK, "delete %s %d", FIRST, (int)r);
  /* A new folder: its cluster is cleared on the card (dir_clear) */
  s0 = card_check_wsectors; c0 = card_check_wcalls; t0 = card_check_ms();
  r = f_mkdir(NEWDIR);
  CHECK(r == FR_OK, "mkdir %s %d", NEWDIR, (int)r);
  OUT("mkdir wsectors=%lu wcalls=%lu ms=%lu", card_check_wsectors - s0, card_check_wcalls - c0, card_check_ms() - t0);
  r = f_unlink(NEWDIR);
  CHECK(r == FR_OK, "delete %s %d", NEWDIR, (int)r);
  return 0;
}

int card_check(void (*out)(const char *)) {
  say = out;
  if (mount()) return 1;
  if (first_alloc()) return 1;
  DWORD nfree;
  FATFS *pfs;
  FRESULT r = f_getfree("", &nfree, &pfs);
  CHECK(r == FR_OK, "getfree %d", (int)r);
  OUT("free clusters=%lu", (unsigned long)nfree);
  if (check_files(0)) return 1;
  CHECK(f_stat(DEL, &fi) == FR_OK, "%s missing", DEL);

  /* Write: more than two clusters, in pieces that do not line up with sectors. */
  unsigned long size = 2ul * fs.csize * 512ul + 1234ul, at = 0;
  r = f_open(&f, NEWF, FA_WRITE | FA_CREATE_ALWAYS);
  CHECK(r == FR_OK, "create %s %d", NEWF, (int)r);
  while (at < size) {
    UINT n = size - at < 2999 ? (UINT)(size - at) : 2999, w;
    for (UINT i = 0; i < n; i++) buf[i] = new_byte(at + i);
    r = f_write(&f, buf, n, &w);
    CHECK(r == FR_OK && w == n, "write %s %d", NEWF, (int)r);
    at += n;
  }
  r = f_close(&f);
  CHECK(r == FR_OK, "close %s %d", NEWF, (int)r);
  if (read_pattern(NEWF, size, new_byte)) return 1;
  r = f_rename(NEWF, MOVED);
  CHECK(r == FR_OK, "rename %d", (int)r);
  r = f_unlink(DEL);
  CHECK(r == FR_OK, "delete %d", (int)r);
  r = f_unmount("");
  CHECK(r == FR_OK, "unmount %d", (int)r);

  if (mount()) return 1;
  if (check_files(1)) return 1;
  r = f_unmount("");
  CHECK(r == FR_OK, "unmount %d", (int)r);
  OUT("RESULT PASS");
  return 0;
}
