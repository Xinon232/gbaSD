# Changelog

## Unreleased

- **EverDrive GBA Pro** (`src/edgba_pro.c`, `docs/everdrive-gba-pro.md`): on
  this cart the `f_` functions of `fatfs/ff.c` use the cart's own file
  system, and `edpro_clock` / `edpro_set_clock` its real-time clock. Switch:
  `GBASD_EVERDRIVE_PRO=1` for `fatfs/` and `src/`. Without it the cart is
  recognised, but its card cannot be used.
- **exFAT on large and full cards** (`fatfs/`, see `docs/fatfs.md` changes
  6 to 8 and `docs/large-cards.md`):
  - Fast free-cluster search (`GBASD_FF_FAST_EXFAT_FREE`, on): the
    allocation bitmap is searched and counted a word at a time. The first
    save after a boot on a nearly full 2 TiB card (128 KiB clusters) took
    83 s on the SuperCard and Omega models, now 3 s; `f_getfree` leaves the
    first free cluster as the hint. Results, card contents and the order of
    writes are R0.15's (fuzzed against it), except that a free run no
    longer wraps from the last cluster to cluster 2 (R0.15's `f_expand`
    could return a block past the end of the volume).
  - `gbasd_alloc_hint(fs, path)` (`fatfs/alloc_hint.c`): one call after
    mounting starts the search at the app's own files; the first save on
    that card then reads 12 sectors and takes 21-33 ms. Every app wires it
    in (one line; gbaplanner's own `core_alloc_hint` can go).
  - exFAT clusters of 32 MiB work (`GBASD_FF_BIG_CLUSTERS`, on): R0.15's
    16-bit cluster size refused them. `FATFS` is 4 bytes larger.
  - `GBASD_FF_MULTI_BUF n` (off by default; 4 suggested, 2 KiB of EWRAM):
    new folders are cleared n sectors per write (1 MiB clusters: Omega
    5.4 s to 1.8 s, SuperCard 3.4 s to 2.5 s), and the bitmap search reads
    ahead into the same buffer.
  - Tests: `tests/fatfs/bitmap_fuzz.py`; the large-card kit has cards with
    1, 4, 16 and 32 MiB clusters (17 cards) and reports the first
    allocation's sector reads and times and the cost of a new folder
    (`--timing`: before / after ROMs on the emulator);
    `equivalence.py` also compares with gbaSD c05eb84 (switches at 0:
    identical).
- **Large cards** (`tests/large_cards/`, see `docs/large-cards.md`):
  `card.py` makes sparse whole-card images (MBR + FAT32 or exFAT, SD
  Association layout) of 32 GiB to 2 TiB − 8 MiB, the largest SDXC card. It
  places given files at the far end of the card. A 2 TiB exFAT card takes
  under 1 MiB of disk. `test_large_cards.py` runs mount / list / read / write
  / rename / delete / remount on 13 cards (now 17), on the host through the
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
