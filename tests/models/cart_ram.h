/* Copyright (C) 2026 halimj. gbaSD, GPL-3.0-or-later. TEST ONLY.
 * Spare cart RAM past the ROM image, for apps that keep data there (gbamp3
 * 15.0 read-ahead, gbavideo 5.5): 0x08800000..0x08FFFFFF holds what was written while the
 * cart's write enable was on (each model decides when it is); loads there
 * return it (0xFFFF before any write). 8-, 16- and 32-bit loads; 16-bit
 * stores only (the models' rules for other ROM writes stay). */
#pragma once
#include <stdint.h>
#include <string.h>
#define CART_RAM_LO 0x08800000u
#define CART_RAM_HI 0x09000000u
static uint16_t cart_ram[(CART_RAM_HI - CART_RAM_LO) / 2];
static unsigned cart_ram_ready, cart_ram_stores;
static int cart_ram_in(uint32_t a) { return a >= CART_RAM_LO && a < CART_RAM_HI; }
static uint16_t *cart_ram_at(uint32_t a) {
  if (!cart_ram_ready) { memset(cart_ram, 0xff, sizeof(cart_ram)); cart_ram_ready = 1; }
  return &cart_ram[(a - CART_RAM_LO) >> 1];
}
static void cart_ram_store16(uint32_t a, uint16_t v) { *cart_ram_at(a & ~1u) = v; cart_ram_stores++; }
static uint32_t cart_ram_load(uint32_t a, unsigned bytes) {
  if (bytes == 1) { uint16_t v = *cart_ram_at(a & ~1u); return (a & 1) ? v >> 8 : v & 255u; }
  if (bytes == 2) return *cart_ram_at(a & ~1u);
  a &= ~3u; return *cart_ram_at(a) | (uint32_t)*cart_ram_at(a + 2) << 16;
}
