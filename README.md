# gbaSD

SD card access for Game Boy Advance homebrew on four kinds of flashcarts, with one
ROM for all of them:

| Cart | Status |
|---|---|
| SuperCard SD and derivatives | Working |
| EZ-Flash Omega | Working |
| EZ-Flash Omega Definitive Edition | Working |
| EverDrive GBA Mini | Expected to work, emulator-tested only |
| EverDrive GBA X5 / X3 | Expected to work, not tested |
| EverDrive GBA Pro | Expected to work, emulator-tested only; through FatFs calls only (see below) |

Part of halimj's GBA apps: https://halimj.itch.io

The cart is detected once at start-up (EverDrive GBA Pro, EverDrive, then Omega, then
SuperCard).

## Contents

| Path | What |
|---|---|
| `include/cart_io.h`, `src/cart_io.c` | Cart detection and one read/write interface for all carts |
| `src/supercard_*`, `src/crc.c` | SuperCard SD driver (from SuperFW by David Guillen Fandos) |
| `src/ezfo_driver.c` | EZ-Flash Omega driver |
| `src/edgba_driver.c` | EverDrive GBA driver (port of krikzz's edio-gba) |
| `src/edgba_pro.c` | EverDrive GBA Pro: files and clock through the cart's own firmware (`docs/everdrive-gba-pro.md`) |
| `include/gbasd_config.h` | Build settings: timeouts, write retries, code placement |
| `tests/models/` | Register-level models of the three carts for exact-ROM tests on mGBA |
| `tests/check_ram_code.py` | Checks a linked ELF: code that runs while the Omega kernel is mapped must not reach the game ROM |
| `tests/build_check.sh` | Compiles the library in the default and the gbamp3 configuration |
| `tests/pro_rename/` | Folders renamed on the EverDrive GBA Pro, with an error or a power cut at every step |
| `tests/host/` | Host tests of the SuperCard driver against a scripted card |
| `tests/large_cards/` | Sparse SD card images of 32 GiB to 2 TiB (FAT32, exFAT, SD layout, files at the far end) and their host and emulator tests (`docs/large-cards.md`) |
| `docs/` | How each driver works, its limits and a hardware test checklist |

## Read this before streaming from the card

**A running DMA (sound, HBlank effects) can damage SuperCard reads**, and emulators do not show it. Stop every DMA channel around `cart_read`, or stand in for it with interrupts. Keep the read routines in IWRAM for speed. The EverDrive GBA Pro offers files, not sectors.

[docs/troubleshooting.md](docs/troubleshooting.md) has the measurements, the code, a diagnosis checklist and a prompt for integrating gbaSD with an LLM.

## Using it

Plain C, no engine dependency. Add the repository as a submodule, compile
everything in `src/` and put `include/` on the include path. Then:

```c
#include "cart_io.h"

if (cart_sd_init() == 0) {              /* detects the cart, starts the card */
    cart_read(buffer, lba, count);      /* 512-byte sectors */
    cart_write(buffer, lba, count);
}
```

`cart_kind` tells which cart was found (`CART_SUPERCARD`, `CART_EZFO`,
`CART_EDGBA`, or one of the `*_NO_CARD` values). A FatFs `diskio.c` only
needs to forward to `cart_read` / `cart_write`.

### Settings

Defaults suit apps that may wait for a slow card. See `gbasd_config.h`:

- `GBASD_SC_IDLE_TIMEOUT`, `GBASD_SC_DATA_TIMEOUT`: SuperCard waits
- `GBASD_SC_WRITE_RETRIES` (default 2), `GBASD_SC_MAX_WRITE_BLOCKS` (default no limit)
- `GBASD_SC_FAST_FN`, `GBASD_SC_CRC7_FN`, `GBASD_SC_CRC16_FN`,
  `GBASD_SC_CMD_IN_IWRAM`, `GBASD_SC_WRITE_IN_EWRAM`: where the SuperCard code lives
- `EZFO_SECTION`, `EZFO_ISA`, `EZFO_OUTER_SECTION`, `EZFO_PROBE_SECTION`,
  `EZFO_PROBE_ISA`: where the Omega code lives (see `ezfo_driver.c`). The
  Omega maps its kernel over the game ROM during SD access, so this code must
  run from RAM; `tests/check_ram_code.py` proves it.

gbamp3 (a music player with full IWRAM) uses short timeouts, no write
retry, and puts the code in its own overlay sections; see
`tests/build_check.sh` for the exact flags.

## FatFs

`fatfs/` holds the FatFs R0.15 the apps share (ChaN's FatFs with the apps'
exFAT power-cut fixes and two FAT fixes: folder growth, and delete /
rename of files with long names), the Butano apps'
`diskio.c`, `exfat_repair`, which repairs exFAT entry sets a power cut
left half written, and `alloc_hint`, which an app calls after mounting so
that the first save on a large, nearly full exFAT card does not search the
whole allocation bitmap. exFAT's free-cluster search is fast and clusters
of up to 32 MiB work (switches on by default). gbamp3's faster exFAT lookup, 32-bit file sizes and
open-by-entry functions are switches in the app's `ffconf.h`, off by
default. A Butano app adds `gbasd/fatfs` to `SOURCES` and `INCLUDES` and
keeps its own `include/ffconf.h`. See `docs/fatfs.md`.

`tests/fatfs/run.sh` runs the FatFs power-cut tests (FAT12, FAT16, FAT32
and exFAT) in both switch configurations, in CI. `tests/exfat_kit/` lets
an app's card tests run on exFAT cards (see its README).
`tests/large_cards/` makes cards of 32 GiB to 2 TiB for the apps' emulator
tests (see `docs/large-cards.md`).

## Testing

- `tests/build_check.sh`: compiles every file in both configurations with
  `-Wall -Wextra -Werror` (needs devkitARM). Runs in CI.
- `tests/host/run.sh`: the SuperCard driver's C code on the host against a
  scripted card (init, CSD and capacity, SDSC/SDHC addressing, every failing
  response, stop after a failed read, write status, retries and limits), in
  both configurations, with AddressSanitizer. Runs in CI.
- `tests/large_cards/test_large_cards.py`: sparse exFAT cards of 60000 MiB
  to 2 TiB − 8 MiB (128 KiB to 32 MiB clusters) and FAT32 cards of 32 GiB
  and 2 TiB − 8 MiB, with files at the far end. Each is mounted, read, written,
  renamed, deleted and remounted through FatFs, `diskio.c` and the SuperCard
  driver on the host (CI, in `tests/fatfs/run.sh`), and through `cart_io` on
  mGBA on all three cart models (needs libmgba-dev and devkitARM).
- The apps run their exact ROMs on mGBA against `tests/models/*.h`: book
  import, editing, saving and music playback on each cart model, with failing,
  slow, write-protected and missing cards. The models are stricter than the
  hardware (the Omega model stops the run if the game ROM is read while the
  kernel is mapped; the EverDrive model checks every command and data CRC).
  They are models, not hardware proof: please report results on real carts.

## Licence

GPL-3.0-or-later, see `LICENSE`. Parts by others keep their notices; see
`CREDITS.md`.
