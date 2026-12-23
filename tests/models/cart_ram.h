/* Copyright (C) 2026 halimj. gbaSD, GPL-3.0-or-later. TEST ONLY.
 * Spare cart RAM past the ROM image, for apps that keep data there (gbamp3
 * 15.0 read-ahead, gbavideo 5.5): 0x08800000..0x08FFFFFF holds what was written while the
 * cart's write enable was on (each model decides when it is); loads there
 * return it (0xFFFF before any write). 8-, 16- and 32-bit loads; 16-bit
 * stores only (the models' rules for other ROM writes stay). */
#pragma once
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <mgba/internal/arm/arm.h>
#define CART_RAM_LO 0x08800000u
#define CART_RAM_HI 0x09000000u
static uint16_t cart_ram[(CART_RAM_HI - CART_RAM_LO) / 2];
static unsigned cart_ram_ready, cart_ram_stores;
/* CART_RAM_OFF=1: the app's ROM image fills this range itself (images above
 * 8 MiB), so loads there come from the image and nothing is spare. */
static int cart_ram_in(uint32_t a) {
  static int off = -1;
  if (a < CART_RAM_LO || a >= CART_RAM_HI) return 0;
  if (off < 0) off = getenv("CART_RAM_OFF") != NULL;
  return !off;
}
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
/* LDM from the spare RAM (a word copy loop compiles to ldmia): the
 * registers in `mask`, lowest first, from a word-aligned start; returns the
 * address after the block (mGBA's loadMultiple, increment modes only). */
static uint32_t cart_ram_ldm(struct ARMCore *c, uint32_t a, int mask, enum LSMDirection d) {
  if (d != LSM_IA && d != LSM_IB) { fprintf(stderr, "CART RAM LDM direction %d\n", (int)d); exit(97); }
  if (d == LSM_IB) a += 4;
  for (int i = 0; i < 16; i++) if (mask & (1 << i)) { c->gprs[i] = (int32_t)cart_ram_load(a, 4); a += 4; }
  return d == LSM_IB ? a - 4 : a;
}
