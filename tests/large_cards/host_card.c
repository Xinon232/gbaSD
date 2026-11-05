/* Host run of the large-card check (card_check.c) on a card image, through
 * FatFs, gbaSD's fatfs/diskio.c and the real SuperCard driver
 * (src/supercard_driver.c; its bus routines replaced by a scripted SDHC/SDXC
 * card, as in tests/host). The scripted card answers CMD9 with a CSD v2 whose
 * C_SIZE matches the image (up to 2 TiB), takes 32-bit block addresses and
 * reads and writes the image file at any LBA with pread / pwrite (a sparse
 * image stays sparse).
 *   host_card IMG      prints card_check's lines, then
 *                      "host block_cnt=N max_read_lba=N max_write_lba=N"
 * gbaSD, GPL-3.0-or-later. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "supercard_driver.h"
#include "cart_io.h"
#include "crc.h"
#include "card_check.h"

bool isgba = true, slowsd = false;
static int fd;
static unsigned long long sectors, max_read, max_write;
static unsigned cmd, arg, rd_lba, wr_lba;
static void fail(const char *what) { fprintf(stderr, "host_card: %s (cmd %u arg %08X)\n", what, cmd, arg); exit(1); }

void send_empty_clocks(unsigned n) { (void)n; }
bool wait_sdcard_idle(unsigned t) { (void)t; return true; }
bool wait_dat0_idle(unsigned t) { (void)t; return true; }
void send_sdcard_commandbuf(const uint8_t *p, unsigned n) {
  if (n != 6 || p[5] != crc7(p, 5)) fail("bad command");
  cmd = p[0] & 63;
  arg = (unsigned)p[1] << 24 | (unsigned)p[2] << 16 | (unsigned)p[3] << 8 | p[4];
  if (cmd == 17 || cmd == 18) rd_lba = arg;   /* SDHC / SDXC: block address */
  if (cmd == 24 || cmd == 25) wr_lba = arg;
}
bool receive_sdcard_response(uint8_t *p, unsigned n, unsigned t) {
  (void)t;
  uint8_t r[20] = {0};
  r[0] = (uint8_t)cmd; r[3] = 9;   /* status: transfer state, ready for data */
  switch (cmd) {
  case 8: r[3] = 1; r[4] = 0xaa; break;
  case 41: r[0] = 63; r[1] = 128 | 64; break;   /* ready, CCS (SDHC / SDXC) */
  case 2: r[0] = 63; break;
  case 3: r[1] = 0x12; r[2] = 0x34; r[3] = 6; break;
  case 9: {
    unsigned cs = (unsigned)(sectors / 1024 - 1);   /* C_SIZE: units of 512 KiB, minus 1 */
    memset(r, 0, sizeof r); r[0] = 63; r[1] = 0x40;
    r[8] = (uint8_t)((cs >> 16) & 63); r[9] = (uint8_t)(cs >> 8); r[10] = (uint8_t)cs;
    break;
  }
  }
  if (p) memcpy(p, r, n < sizeof r ? n : sizeof r);
  return true;
}
int sc_read_sectors_w0(uint8_t *b, unsigned n, unsigned t) {
  (void)t;
  if ((unsigned long long)rd_lba + n > sectors) return 1;
  if (pread(fd, b, (size_t)n * 512, (off_t)rd_lba * 512) != (ssize_t)n * 512) fail("pread");
  if (rd_lba + n - 1ull > max_read) max_read = rd_lba + n - 1ull;
  rd_lba += n;
  return 0;
}
int sc_read_sectors_w1(uint8_t *b, unsigned n, unsigned t) { return sc_read_sectors_w0(b, n, t); }
int sc_write_sectors_w0(const uint8_t *b, unsigned n, unsigned t) {
  (void)t;
  if ((unsigned long long)wr_lba + n > sectors) return 1;
  if (pwrite(fd, b, (size_t)n * 512, (off_t)wr_lba * 512) != (ssize_t)n * 512) fail("pwrite");
  if (wr_lba + n - 1ull > max_write) max_write = wr_lba + n - 1ull;
  wr_lba += n;
  return 0;
}
int sc_write_sectors_w1(const uint8_t *b, unsigned n, unsigned t) { return sc_write_sectors_w0(b, n, t); }

/* cart_io.c's SuperCard path (its cart detection reads GBA registers). */
unsigned cart_kind = CART_SUPERCARD;
unsigned long card_check_sectors, card_check_calls, card_check_wsectors, card_check_wcalls;
unsigned long card_check_ms(void) { return 0; }
unsigned cart_read(void *buffer, uint32_t lba, unsigned count) {
  card_check_sectors += count; card_check_calls++;
  return sdcard_read_blocks((uint8_t *)buffer, lba, count);
}
unsigned cart_write(const void *buffer, uint32_t lba, unsigned count) {
  card_check_wsectors += count; card_check_wcalls++;
  return sdcard_write_blocks((const uint8_t *)buffer, lba, count);
}

static void out(const char *s) { puts(s); }

int main(int argc, char **argv) {
  if (argc != 2) { fprintf(stderr, "usage: host_card IMG\n"); return 2; }
  fd = open(argv[1], O_RDWR);
  if (fd < 0) { perror(argv[1]); return 1; }
  off_t size = lseek(fd, 0, SEEK_END);
  if (size % (512 * 1024) || size < 4096ll * 512 * 1024) fail("image size is not a multiple of 512 KiB above 2 GiB (SDHC / SDXC)");
  sectors = (unsigned long long)size / 512;
  t_card_info info;
  unsigned e = sdcard_init(&info);
  if (e) { printf("init error %u\n", e); return 1; }
  printf("init block_cnt=%lu sdhc=%d\n", (unsigned long)info.block_cnt, (int)info.sdhc);
  if (info.block_cnt != sectors || !info.sdhc) fail("CSD block count differs from the image");
  int rc = card_check(out);
  printf("host block_cnt=%lu max_read_lba=%llu max_write_lba=%llu\n", (unsigned long)info.block_cnt, max_read, max_write);
  close(fd);
  return rc;
}
