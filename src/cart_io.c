/* Which cart the SD card is on: SuperCard SD, EZ-Flash Omega, EverDrive GBA or
 * EverDrive GBA Pro (GBASD_EVERDRIVE_PRO=1).
 * Copyright (C) 2026 halimj. Part of gbaSD, GPL-3.0-or-later (LICENSE). */
#include "cart_io.h"
#include "ezfo_driver.h"
#include "edgba_driver.h"
#include "edgba_pro.h"
#include "supercard_driver.h"

#define REG_WAITCNT_ (*(volatile uint16_t *)0x04000204)

unsigned cart_kind = CART_UNKNOWN;

unsigned cart_detect(void) {
  if (cart_kind != CART_UNKNOWN) return cart_kind;
#if defined(GBASD_EVERDRIVE_PRO) && GBASD_EVERDRIVE_PRO
  switch (edpro_detect()) {
  case EDPRO_READY: return cart_kind = CART_EDPRO;
  case EDPRO_NO_CARD: return cart_kind = CART_EDPRO_NO_CARD;
  default: break;
  }
#endif
  /* Then the other EverDrives: their configuration register is where the
   * Omega check writes its lock value. */
  switch (edgba_detect()) {
  case EDGBA_READY: return cart_kind = CART_EDGBA;
  case EDGBA_NO_CARD: return cart_kind = CART_EDGBA_NO_CARD;
  default: break;
  }
  switch (ezfo_detect()) {
  case EZFO_READY: cart_kind = CART_EZFO; break;
  case EZFO_NO_CARD: cart_kind = CART_EZFO_NO_CARD; break;
  default: cart_kind = CART_SUPERCARD; break;
  }
  return cart_kind;
}

unsigned cart_sd_init(void) {
  unsigned kind = cart_detect();
  if (kind == CART_EZFO || kind == CART_EDGBA || kind == CART_EDPRO) return 0;
  if (kind == CART_EZFO_NO_CARD || kind == CART_EDGBA_NO_CARD || kind == CART_EDPRO_NO_CARD) return 1;
  REG_WAITCNT_ = 0x40c0;
  set_supercard_mode(MAPPED_SDRAM, true, true);
  t_card_info info;
  return sdcard_init(&info);
}

unsigned cart_read(void *buffer, uint32_t lba, unsigned count) {
  if (cart_kind == CART_EZFO) return ezfo_read(buffer, lba, count);
  if (cart_kind == CART_EDGBA) return edgba_read(buffer, lba, count);
  if (cart_kind == CART_EDPRO) return 1;   /* no sectors: files only */
  return sdcard_read_blocks((uint8_t *)buffer, lba, count);
}

unsigned cart_write(const void *buffer, uint32_t lba, unsigned count) {
  if (cart_kind == CART_EZFO) return ezfo_write(buffer, lba, count);
  if (cart_kind == CART_EDGBA) return edgba_write(buffer, lba, count);
  if (cart_kind == CART_EDPRO) return 1;
  return sdcard_write_blocks((const uint8_t *)buffer, lba, count);
}
