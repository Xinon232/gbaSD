/* GBA side of the large-card check: cart_io (cart detection, then the
 * SuperCard, EZ-Flash Omega or EverDrive driver) under FatFs and gbaSD's
 * diskio.c, then card_check(). The text goes to EWRAM at 0x0203F008, and
 * the word at 0x0203F000 becomes "DONE" at the end (emu_runner.c waits for
 * it). A VBlank interrupt runs throughout (handler at 03007FFC, so the
 * EZ-Flash Omega model's in-game IRQ hook has a literal to patch). On a
 * SuperCard the driver is started a second time to print the block count
 * the card's CSD gives. gbaSD, GPL-3.0-or-later. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "cart_io.h"
#include "card_check.h"
#include "supercard_driver.h"

#define RESULT_WORD (*(volatile uint32_t *)0x0203F000)
#define RESULT_TEXT ((char *)0x0203F008)
#define RESULT_MAX (0x1000 - 8 - 1)
static unsigned used;
static volatile unsigned vblanks;

__attribute__((target("arm"), section(".iwram"), noinline)) static void irq(void) {
  uint16_t f = *(volatile uint16_t *)0x04000202;
  if (f & 1) vblanks++;
  *(volatile uint16_t *)0x04000202 = f;
  *(volatile uint16_t *)0x03007FF8 |= f;
}

static void out(const char *s) {
  size_t n = strlen(s);
  if (used + n + 1 > RESULT_MAX) return;
  memcpy(RESULT_TEXT + used, s, n);
  used += n;
  RESULT_TEXT[used++] = '\n';
  RESULT_TEXT[used] = 0;
}

int main(void) {
  char line[64];
  RESULT_WORD = 0;
  RESULT_TEXT[0] = 0;
  *(volatile uint32_t *)0x03007FFC = (uint32_t)irq;
  *(volatile uint16_t *)0x04000004 = 1 << 3;   /* DISPSTAT: VBlank IRQ */
  *(volatile uint16_t *)0x04000200 = 1;        /* IE: VBlank */
  *(volatile uint16_t *)0x04000208 = 1;        /* IME */
  unsigned e = cart_sd_init();
  snprintf(line, sizeof line, "cart kind=%u init=%u", cart_kind, e);
  out(line);
  if (!e && cart_kind == CART_SUPERCARD) {
    t_card_info info;
    unsigned e2 = sdcard_init(&info);
    snprintf(line, sizeof line, "csd init=%u block_cnt=%lu sdhc=%d", e2, (unsigned long)info.block_cnt, (int)info.sdhc);
    out(line);
  }
  if (!e) card_check(out);
  else out("RESULT FAIL cart_sd_init");
  snprintf(line, sizeof line, "vblanks %u", vblanks);
  out(line);
  RESULT_WORD = 0x454E4F44u;   /* "DONE" */
  for (;;) {}
}
