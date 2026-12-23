/* TEST ONLY: runs rom.c on the EverDrive GBA Pro model until it is done.
 * runner ROM BOX_ADDRESS; prints: result, last progress. Env: the model's. */
#include <stdio.h>
#include <stdlib.h>
#include <mgba/core/core.h>
#include <mgba/core/config.h>
#include <mgba-util/vfs.h>
#include <mgba/internal/gba/gba.h>
#define EDGBA_PRO_MODEL
#include "../models/edgba_model.h"
int main(int argc, char **argv) {
  static color_t v[240 * 160];
  if (argc != 3) return 2;
  struct mCore *c = mCoreFind(argv[1]);
  if (!c || !c->init(c)) return 3;
  mCoreInitConfig(c, NULL);
  mCoreConfigSetIntValue(&c->config, "logLevel", 0);
  mCoreLoadForeignConfig(c, &c->config);
  c->setVideoBuffer(c, v, 240);
  struct VFile *f = VFileOpen(argv[1], O_RDONLY);
  if (!f || !c->loadROM(c, f)) return 4;
  c->reset(c);
  model_install(c);
  uint32_t box = strtoul(argv[2], 0, 16);
  for (unsigned i = 0; i < 60000; i++) {
    c->runFrame(c);
    if (c->busRead32(c, box) == 0x600D600Du) {
      printf("%u %u %u\n", c->busRead32(c, box + 4), c->busRead32(c, box + 8), c->busRead32(c, box + 12));
      return 0;
    }
  }
  return 5;
}
