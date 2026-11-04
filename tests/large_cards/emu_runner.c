/* mGBA runner for the large-card ROM (rom_main.c) on one of gbaSD's cart
 * models (tests/models): SuperCard SD by default, -DEZFO_MODEL: EZ-Flash
 * Omega (EZFO_IRQ_HOOK=1: its in-game IRQ hook), -DEDGBA_MODEL: EverDrive
 * GBA. SD_IMAGE is the card; it is written in place (SD_ALLOW_INDEX_WRITES).
 *   emu_runner ROM [MAX_FRAMES]   prints the ROM's lines, then
 *                                 "model max_lba=N high_reads=N sd_reads=N sd_writes=N frames=N"
 * Exit 0 when the ROM finished (whatever its RESULT), 1 when it did not
 * within MAX_FRAMES (default 36000). TEST ONLY, not hardware proof.
 * gbaSD, GPL-3.0-or-later. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <mgba/core/core.h>
#include <mgba/core/config.h>
#include <mgba/core/timing.h>
#include <mgba/internal/gba/gba.h>
#include <mgba-util/vfs.h>
#ifdef EZFO_MODEL
#include "../models/ezfo_model.h"
#elif defined(EDGBA_MODEL)
#include "../models/edgba_model.h"
#else
#include "../models/scsd_model.h"
#endif

int main(int argc, char **argv) {
  if (argc < 2) return 2;
  unsigned max_frames = argc > 2 ? (unsigned)strtoul(argv[2], 0, 0) : 36000;
  struct mCore *core = mCoreFind(argv[1]);
  if (!core || !core->init(core)) return 3;
  mCoreInitConfig(core, NULL);
  mCoreConfigSetIntValue(&core->config, "idleOptimization", 0);
  mCoreConfigSetIntValue(&core->config, "logLevel", 0);
  mCoreLoadForeignConfig(core, &core->config);
  static color_t pixels[240 * 160];
  core->setVideoBuffer(core, pixels, 240);
  struct VFile *v = VFileOpen(argv[1], O_RDONLY);
  if (!v || !core->loadROM(core, v)) return 4;
  core->reset(core);
  setenv("SD_ALLOW_INDEX_WRITES", "1", 0);
  model_install(core);
  unsigned frame = 0;
  int done = 0;
  while (frame < max_frames) {
    core->runFrame(core);
    frame++;
    if (core->busRead32(core, 0x0203F000) == 0x454E4F44u) { done = 1; break; }
  }
  for (uint32_t a = 0x0203F008; a < 0x02040000; a++) {
    uint8_t c = core->busRead8(core, a);
    if (!c) break;
    putchar(c);
  }
  printf("model max_lba=%u high_reads=%u sd_reads=%u sd_writes=%u frames=%u\n", max_lba, high_reads, sd_reads, sd_writes, frame);
#ifdef EZFO_MODEL
  ez_report(stdout);
#elif defined(EDGBA_MODEL)
  ed_report(stdout);
#endif
  core->deinit(core);
  if (image_file) fclose(image_file);
  return done ? 0 : 1;
}
