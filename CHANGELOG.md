# Changelog

## Unreleased

- **Large cards** (`tests/large_cards/`, see `docs/large-cards.md`):
  `card.py` makes sparse whole-card images (MBR + FAT32 or exFAT, SD
  Association layout) of 32 GiB to 2 TiB − 8 MiB, the largest SDXC card. It
  places given files at the far end of the card. A 2 TiB exFAT card takes
  under 1 MiB of disk. `test_large_cards.py` runs mount / list / read / write
  / rename / delete / remount on 13 cards, on the host through the
  SuperCard driver and on mGBA through `cart_io` on all three cart models.
  - Cart models: an image above 4 GiB is an SDHC/SDXC card on the SuperCard
    and EverDrive models, and their CSD C_SIZE is the image's size (up to
    2 TiB). Before, the SuperCard model said 4 GiB for every SDHC card, so
    an app's card-size check (gbamp3's 32 GiB limit) could not be tested.
    Images up to 4 GiB behave as before.
  - exFAT kit: `exfat_read.py` and the mtools stand-ins also take whole-card
    images. FAT32 whole cards go to the real mtools at the partition's
    offset.
  - No library change: `src/` and `fatfs/` have no large-card limit.
- **FatFs in gbaSD** (`fatfs/`, see `docs/fatfs.md`): the FatFs R0.15 the
  apps carry, one copy for all: `ff.c`, `ff.h`, `ffunicode.c`,
  `ffsystem.c`, the Butano apps' `diskio.c` / `diskio.h`, and
  `exfat_repair.c/.h`. Apps keep their own `ffconf.h`
  (`fatfs/ffconf_example.h` shows every setting).
  - The three exFAT power-cut fixes of gbaplanner, gbawriter, gbavocab,
    gbareader and gbamp3.
  - gbamp3's changes behind switches set in `ffconf.h`, off by default:
    `GBASD_FF_FAST_EXFAT_LOOKUP`, `GBASD_FF_FSIZE32`,
    `GBASD_FF_OPEN_ENTRY`. Compiled with each app's settings the code is
    the same as the app's own copy (`tests/fatfs/equivalence.py`).
  - New fix, FAT12/16/32: a folder's new cluster is cleared on the card
    before the folder is linked to it. A power cut while a folder grew
    could leave old file data in the folder, listed as garbage names.
  - New fix, FAT12/16/32: deleting a file's entries (`f_unlink`,
    `f_rename`) marks the 8.3 short-name entry deleted on the card before
    the long-name entries (`GBASD_FF_FAT_REMOVE_ORDER_FIX`, on). R0.15 did
    it the other way round: a power cut between the two sector writes of
    entries over a sector boundary left the file visible under its 8.3
    alias (`ADIARY~1.TXT`; found by gbawriter's FAT16 power-cut sweep). A
    cut now leaves at most orphaned long-name entries, which every reader
    skips. Same sector writes (a same-folder rename sometimes one fewer).
- **Tests**: `tests/fatfs/run.sh` (CI): exfat_repair (360 cases), exFAT
  folder growth on fragmented and contiguous cards, and a new power-cut
  sweep of folder growth on FAT12, FAT16, FAT32 and exFAT, and one of
  delete / rename of long-named files over a sector boundary
  (`remove_cut.py`), each in both switch configurations; both must fail
  with their FAT fix switched off. `tests/exfat_kit/`: the apps' exFAT card-tool kit
  (mtools stand-ins, exfat_tool, exfat_read.py) merged into one, for the
  apps' tests to share. `tests/build_check.sh` compiles `fatfs/` too.
