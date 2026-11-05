# FatFs in gbaSD

`fatfs/` is the FatFs the GBA apps share: gbaplanner, gbawriter, gbavocab
and gbareader (Butano), and gbamp3 (its own build). Before it, each app
carried its own copy; the copies of the four Butano apps were the same code,
and gbamp3's had three changes of its own. They are now one source with
switches.

## Contents

| File | What |
|---|---|
| `ff.c`, `ff.h` | FatFs R0.15 w/patch1 by ChaN (`FF_DEFINED` 80286), with the changes below |
| `ffunicode.c`, `ffsystem.c`, `diskio.h` | FatFs R0.15, unchanged |
| `diskio.c` | The Butano apps' disk glue: `disk_read` / `disk_write` forward to `cart_read` / `cart_write` (`include/cart_io.h`), `disk_ioctl` answers `GET_SECTOR_SIZE` (512) |
| `exfat_repair.c`, `exfat_repair.h` | Repairs exFAT entry sets a power cut left half written (written for gbaplanner, used by all five apps; the header is its full reference) |
| `alloc_hint.c`, `alloc_hint.h` | `gbasd_alloc_hint()`: after a mount, starts FatFs' free-cluster search where the app's own files are (exFAT keeps no hint on the card; the header is its full reference) |
| `ffconf_example.h` | An example `ffconf.h` (the Butano apps' settings, every gbaSD switch shown). Not compiled: the app keeps its own `ffconf.h` |

All files use LF line endings (ChaN's files are CRLF; only the line endings
differ). There is no `ffconf.h` in `fatfs/`: `ff.h` includes `"ffconf.h"`,
and since `fatfs/` has none, the compiler finds the app's on its include
path.

## Changes to R0.15

Every change carries a `gbaSD:` comment in `ff.c` / `ff.h`.

1. **exFAT, `create_chain`: end the chain at a new fragment before linking
   it.** When a file or folder in a FAT chain gets a cluster that is not
   next to its last one, R0.15 linked the last fragment to the new cluster
   before the new cluster's FAT entry was written. A power cut in between
   left a link to a stale FAT entry, and the next stretch failed with
   FR_INT_ERR. Now the new cluster is marked end-of-chain first. (From
   gbaplanner / gbawriter / gbavocab / gbareader / gbamp3.)
2. **exFAT, `dir_next`: a sub-folder ends at its data length**, not at the
   end of its FAT chain. A cut while a folder grew can leave one cluster
   linked but not counted (and not cleared); R0.15 then read it as entries.
   Stretching the folder again takes that cluster and clears it. (Same
   origin.)
3. **exFAT, `dir_register`: a new entry set that takes two new clusters
   extends the folder by both** (512-byte clusters, a long name, the
   folder's last cluster full). R0.15 added one cluster, leaving the set's
   end past the data length (fsck.exfat error; with change 2: FR_INT_ERR).
   (Same origin.)
4. **FAT12/16/32, `dir_next`: a new folder cluster is cleared before the
   folder is linked to it** (new in gbaSD; `GBASD_FF_FAT_STRETCH_FIX`, on).
   When a folder grew, R0.15 marked the new cluster end-of-chain and linked
   the folder's last cluster to it in the FAT window, then `dir_clear`
   wrote that window back before writing the zeros. A cut after the FAT
   sector and before the last zero sector left the folder ending in a
   cluster of old file data: PCs list garbage names, fsck.fat finds bad
   entries, FatFs may fail. Now `dir_next` takes the cluster with
   `create_chain_ex(obj, clst, 0)` (the same cluster `create_chain` would
   choose, marked end-of-chain, not linked), clears it, and links it after
   that. A cut at any write leaves the folder with exactly its old entries
   (plus, after the link, an empty cluster, then the new entries).
   Leftovers a cut can cause, all harmless (fsck.fat -n reports them; a PC
   or fsck frees or fixes them; FatFs ignores them):
   - a cluster marked end-of-chain that nothing links to ("Reclaimed 1
     unused cluster"): the new folder cluster (cut before the link), or the
     new file's data cluster (cut before its entry; R0.15 does the same);
   - "FATs differ but appear to be intact. Using first FAT.": the cut came
     between a FAT sector and its copy in the second FAT (every FAT write in
     R0.15 works this way; the first FAT is the newer one, and FatFs and PCs
     use it);
   - "Free cluster summary wrong" (FAT32): the FSINFO free-cluster hint;
   - "Orphaned long file name part" / "A new long file name starts within
     an old one": a new entry block spanning two sectors whose long-name
     entries reached the card but not its short-name entry (no file; R0.15
     writes any block over a sector boundary this way, growth or not).
   Cost: the FAT sector holding the link is written once more per folder
   growth (two sector writes with two FATs), about 50 bytes of code (Thumb
   -O2). exFAT keeps its own order (changes 1 and 2 cover it).
   `GBASD_FF_FAT_STRETCH_FIX 0` brings back R0.15's order; only the tests
   use it.
5. **FAT12/16/32, `dir_remove`: the short-name entry is deleted on the card
   before the long-name entries** (new in gbaSD;
   `GBASD_FF_FAT_REMOVE_ORDER_FIX`, on). A file with a long name has its
   long-name (LFN) entries and then its 8.3 short-name entry (SFN).
   R0.15 marked them deleted in that order; when they cross a sector
   boundary, the LFN sector was written first, and a power cut before the
   SFN sector left the file visible under its 8.3 alias (`ADIARY~1.TXT`
   for `A diary 13.07.2026.txt`): after an interrupted `f_unlink`, or
   next to the renamed file after an interrupted `f_rename` (which
   registers the new entry, then deletes the old one with `dir_remove`, in
   the same folder and across folders alike). Found by gbawriter's FAT16
   power-cut sweep (42 of 2,861 cuts). Now `dir_remove` marks the SFN entry
   and the block's LFN entries in the SFN's sector first, then goes back to
   the first LFN entry and marks the ones in the sector(s) before. FatFs
   has a single window, so the SFN sector is written to the card (the
   window flushed) before any other sector is loaded and changed. A cut can
   now leave only orphaned LFN entries, which FatFs, mtools, Linux and
   Windows skip; never a visible alias. Leftovers fsck.fat -n reports, all
   harmless (a PC's fsck removes them):
   - "Orphaned long file name part ..." / "A new long file name starts
     within an old one.": LFN entries without their SFN entry (the old
     file's, or, as in R0.15, a new block whose LFN sector reached the card
     before its SFN sector);
   - "Long filename fragment "..." found outside a LFN sequence. (Maybe the
     start bit is missing on the last fragment)": the same for a block over
     three sectors (a name of about 200 characters or more), cut after its
     first LFN sector was written too;
   - "Reclaimed N unused clusters": `f_unlink` cut after the entry was
     deleted, before the file's clusters were freed (R0.15 order);
   - "FATs differ but appear to be intact" and "Free cluster summary
     wrong" (FAT32), as under change 4.
   Unchanged from R0.15: `f_rename` cut after the new entry reached the card
   and before the old one was deleted lists the file under both names, the
   two entries sharing its clusters (FatFs calls it a critical section;
   fsck.fat: "... and ... share clusters"). It reads the same under both
   names. With change 5 a same-folder rename whose new and old SFN entries
   are in one sector switches names in that one write.
   Cost: no sector writes more than R0.15 (the same sectors, the SFN one
   first; a same-folder rename sometimes one fewer), no RAM, about 160 bytes
   of code (Thumb -O2). exFAT keeps R0.15's order (its entry sets are
   checked by checksum; `exfat_repair` handles a torn one).
   `GBASD_FF_FAT_REMOVE_ORDER_FIX 0` brings back R0.15's order; only the
   tests use it.
6. **exFAT: fast free-cluster search and count** (new in gbaSD;
   `GBASD_FF_FAST_EXFAT_FREE`, on). exFAT keeps no free-space hint on the
   card (FAT32 has FSInfo), so after every mount the first allocation
   (`create_chain`, `f_expand`, through `find_bitmap`) searched the
   allocation bitmap from cluster 2, bit by bit through the window. On a
   nearly full card with its free space at the end that is the whole
   bitmap: 2 TiB with 128 KiB clusters is 2 MiB, 4105 sectors, and took
   **83 s** on the SuperCard and Omega models (the first save after every
   boot). Almost all of it was the bit loop (4096 steps per sector), not the
   reads. Now:
   - `find_bitmap` takes 8 clusters per byte compare and 32 per word compare
     where they are all in use (and, while it counts a free run for
     `f_expand`, all free); single bits only at the edges of a run.
     `f_getfree` counts 32 at a time (all used / all free) and pops the
     rest. Same model, same card: **3.1 s** (SuperCard), 2.4 s (Omega).
   - `f_getfree` (which reads the whole bitmap anyway) leaves a hint when
     FatFs has none: the word of the first free cluster. A search from there
     finds exactly what a search from cluster 2 finds, so where data goes is
     unchanged.
   - Optional read-ahead with `GBASD_FF_MULTI_BUF` (change 8): sectors the
     window does not hold are read into that buffer, the first one through
     the window as before, then 2, 4, ... at a time (a search that ends in
     the next sector reads no more than R0.15). `f_getfree` reads full
     buffers. Fewer `disk_read` calls (4105 to 524 on 2 TiB); in the models
     the time hardly changes (their reads are cheap), on a card with a
     costly command it saves the command overhead.
   - Coherence: the sector in the window is always taken from the window
     (it may hold changes not on the card yet); before a buffered read a
     dirty window is written back (as `move_window` would do at that point,
     so the card sees the same writes in the same order); the buffer is only
     valid during one call. `tests/fatfs/bitmap_fuzz.py` checks the card
     image and the sequence of sector writes against R0.15's.
   - One behaviour differs from R0.15: a run of free clusters no longer goes
     on from the last cluster to cluster 2. R0.15's `find_bitmap` counted
     such a run as contiguous, so `f_expand` could return a block past the
     end of the volume (or FR_INT_ERR from `change_bitmap` when the bits
     past the last cluster were set). It needs cluster 2 free, which a card
     never has (the bitmap starts there on every formatter), so the
     results are the same in practice; the fuzz reaches it by freeing
     cluster 2.
   The search still goes round the whole card when nothing is free after
   the hint, so the 3 s remain for a card used that way without a hint: the
   app's part is one call of `gbasd_alloc_hint` after mounting (below),
   which made the first allocation on that card **21-33 ms** (2 + 10
   sectors read instead of 4105).
   Cost (`find_bitmap` / `f_getfree` / `bm_sector`): Thumb -O2 +452 bytes of
   code (ff.c 17017 to 17469 bytes, Butano apps' settings); gbamp3's -O3
   ARM build −708 bytes (37145 to 36437: R0.15's bit loop unrolled more);
   no RAM; stack +24 bytes (`create_chain_ex`, which `find_bitmap` is
   inlined into) and +32 (`f_getfree`). `GBASD_FF_FAST_EXFAT_FREE 0` brings
   back R0.15's code; only the tests use it.
7. **exFAT: clusters of 32 MiB** (new in gbaSD; `GBASD_FF_BIG_CLUSTERS`,
   on). exFAT allows clusters up to 32 MiB (sector and cluster shifts add
   up to 25 at most). R0.15 kept the cluster size in sectors in a 16-bit
   `FATFS.csize`: 65536 sectors became 0 and the volume was refused
   (FR_NO_FILESYSTEM; the kit's own tool could not open it either). Now
   `csize` is a `DWORD`, the mount checks the exFAT limit instead, and the
   volume-size check multiplies in 64 bits. Every use of `csize` was
   checked: the cluster-to-sector math (`clst2sect`, `bitbase`, `f_lseek`,
   fast-seek link maps, `f_read` / `f_write` multi-sector paths and their
   clip at the cluster end, `dir_sdi`, `dir_clear`, `f_expand`,
   `f_getfree`, `f_mkdir`'s folder size, `GBASD_FF_FSIZE32` and
   `GBASD_FF_OPEN_ENTRY` paths) uses `UINT` / `DWORD` / `LBA_t` or casts to
   `DWORD` first; a cluster of 32 MiB is 2^25 bytes, so byte counts still
   fit in 32 bits. `exfat_repair.c`, `alloc_hint.c` and the apps' own uses
   (gbareader's seek, test helpers) widen it first. FAT12/16/32 keep at
   most 128 sectors. Cost: `FATFS` grows by 4 bytes (572 to 576 bytes with
   512-byte sectors; `win` moves from offset 60 to 64 and stays aligned),
   code −60 bytes (Thumb) / −16 (gbamp3 ARM). With
   `GBASD_FF_BIG_CLUSTERS 0` (tests only) the old `WORD` and the refusal
   come back.
8. **New folders cleared several sectors per write** (new in gbaSD;
   `GBASD_FF_MULTI_BUF`, 0 = off, per app). `dir_clear` writes zeros over
   a new folder cluster (`f_mkdir`, a folder that grows), one sector per
   `disk_write` from the window. With large clusters that is slow: a 1 MiB
   cluster is 2048 writes, 3.4 s on the SuperCard model, 5.4 s on the
   Omega, 6.2 s on the EverDrive; 32 MiB clusters took 109 / 174 / 199 s.
   With `GBASD_FF_MULTI_BUF n` (n > 1) a static buffer of n sectors is
   zeroed and written n sectors per call, in the same order, to the same
   sectors (a power cut leaves the same states; the window holds the
   cluster's first sector afterwards, as before; the FAT stretch fix's
   order, clear before link, is unchanged). Measured (1 MiB / 32 MiB
   clusters, `f_mkdir`): SuperCard 3.4 s to 2.5 s (n = 4) / 2.4 s (8);
   109 s to 75 s (8); Omega 5.4 s to 1.8 s (4 or 8); 174 s to 56 s (8);
   EverDrive 6.2 s to 5.3 s (4); 199 s to 165 s (8).
   n = 4 gives nearly all of it; 32 is hardly better than 8 (full table in
   `docs/large-cards.md`). The rest is the
   drivers' cost per sector (the folder must be zeroed: FatFs, Linux and
   Windows treat entries after the first unused one as unused only while
   the rest is zero). The same buffer serves change 6's read-ahead. Cost:
   n × 512 bytes of `.bss` (`GBASD_FF_MULTI_BUF_ATTR` places it: Butano and
   devkitARM put `.bss` in IWRAM, so give
   `__attribute__((section(".sbss")))` for EWRAM; gbamp3's `.bss` is in
   EWRAM), +284 bytes of Thumb code with n = 8 (+680 ARM -O3). Not with
   `FF_FS_REENTRANT` and several volumes (one buffer).

### Switches (from gbamp3, off by default)

Set in the app's `ffconf.h` (`ff.h` gives each the default when it is not
set; the fixes' own switches, `GBASD_FF_FAT_STRETCH_FIX`,
`GBASD_FF_FAT_REMOVE_ORDER_FIX`, `GBASD_FF_FAST_EXFAT_FREE` and
`GBASD_FF_BIG_CLUSTERS`, default 1, are for the tests only):

| Switch | Default | With 1 |
|---|---|---|
| `GBASD_FF_FAST_EXFAT_LOOKUP` | 0 | An exFAT file lookup (`dir_find`) reads the name hash of each entry block from its stream entry in place, and skips a block whose hash differs without copying it and checking its checksum (`dir_skip`). gbamp3: a lookup in a folder of songs was several times slower than on FAT and starved the audio. A torn block whose hash differs is then not seen by the lookup (FR_NO_FILE instead of FR_INT_ERR); `exfat_repair_dir` still finds it |
| `GBASD_FF_FSIZE32` | 0 | `FSIZE_t` stays 32-bit with exFAT (no 64-bit divisions in seeks; a playlist opened a frame later on any card); exFAT sizes of 4 GiB or more read as 4 GiB - 1 (`ld_fsize`); `f_write`'s 4 GiB check applies to exFAT too and `f_lseek`'s clip is gone |
| `GBASD_FF_OPEN_ENTRY` | 0 | `f_open_entry(fp, parent, fno)` / `f_opendir_entry(dp, parent, fno)` open what `f_readdir` just returned without a second path lookup (the file read-only); `FILINFO` gains `fstat` (exFAT: 2 = contiguous) and `fclust` (start cluster), and on exFAT `fsize` also holds a folder's size |

| `GBASD_FF_MULTI_BUF` | 0 | n > 1: an n-sector static buffer for multi-sector card access: exFAT bitmap read-ahead (change 6) and new-folder zeros n sectors per write (change 8). `GBASD_FF_MULTI_BUF_ATTR` (default empty) gives its section |

gbaplanner, gbawriter, gbavocab and gbareader use none of the first three;
gbamp3 sets all three. `GBASD_FF_MULTI_BUF 4` (2 KiB) is suggested for
every app (EWRAM; see "Wiring the large-card helpers").

### Same code as the apps' copies

`tests/fatfs/equivalence.py` (a local check: it needs the app checkouts next
to gbaSD and devkitARM) compiles `fatfs/ff.c` with each app's `ffconf.h` and
compiler flags (Butano's `-O2 -mthumb`, gbamp3's `-O3 -marm -mlong-calls
...`, and the host gcc at `-O2`) and compares the object code with the
app's own `ff.c`, section by section (`objdump -dr` of every function, and
the data):

- switches off, `GBASD_FF_FAT_STRETCH_FIX 0` and
  `GBASD_FF_FAT_REMOVE_ORDER_FIX 0`: identical to gbaplanner's,
  gbawriter's, gbavocab's and gbareader's FatFs;
- switches on, both fixes 0: identical to gbamp3's;
- with the stretch fix: only `create_chain` (now `create_chain_ex`),
  `dir_next`, and the functions the compiler inlines them into or lays out
  around them (`f_write`, `f_lseek`, `f_mkdir`, ...) differ;
- with both fixes, against the stretch fix alone: only `dir_remove`
  differs (gbamp3's flags: also `f_unlink` and `f_rename`, which it is
  inlined into; host gcc: also the unwind table);
- all of the above with `GBASD_FF_FAST_EXFAT_FREE 0` and
  `GBASD_FF_BIG_CLUSTERS 0`; then gbaSD's own `ff.c` of c05eb84 (from
  git) against today's with those two at 0: identical, for every app's
  settings and flags; `GBASD_FF_FAST_EXFAT_FREE 1` against 0: only
  `create_chain_ex` (with `find_bitmap` inlined) and `f_getfree` differ;
  `GBASD_FF_BIG_CLUSTERS 1` moves the `FATFS` fields after `csize`, so most
  functions differ (the number is printed).

An app that already uses gbaSD's FatFs is compared with its own copy as
its git history holds it (the commit before its `ff.c` was deleted).

It also checks that `ffunicode.c`, `ffsystem.c`, `diskio.h`, `diskio.c` and
`ff.h` (switch blocks taken out) are the apps' text.

## Using it

### From a Butano app

With gbaSD as a submodule in `gbasd/`:

```make
SOURCES     :=  src gbasd/src gbasd/fatfs
INCLUDES    :=  include gbasd/include gbasd/fatfs
```

- Keep `include/ffconf.h` (start from `gbasd/fatfs/ffconf_example.h`; the
  app's current one works as it is).
- Delete the app's own `ff.c`, `ffunicode.c`, `ffsystem.c`, `diskio.c`,
  `exfat_repair.c` and **also** `ff.h`, `diskio.h`, `exfat_repair.h`: with
  `include` first in `INCLUDES`, a stale `include/ff.h` would be found
  before `gbasd/fatfs/ff.h`.
- `gbasd/fatfs/diskio.c` uses `cart_io` from `gbasd/src`, which the app
  already compiles.

### From gbamp3 (build.py)

gbamp3 keeps its own `player/src/diskio.c` (it polls the audio during card
access), so it compiles `ff.c`, `ffunicode.c` and `exfat_repair.c` from
`gbasd/fatfs` by name instead of the folder (not `diskio.c`; `ffsystem.c` is
not needed with `FF_USE_LFN 1`):

```python
FATFS = R / 'gbasd/fatfs'
FATFS_SRC = [FATFS / 'ff.c', FATFS / 'ffunicode.c', FATFS / 'exfat_repair.c']
# in the source list: FATFS_SRC instead of sorted((D/'vendor/fatfs').glob('*.c'))
# (and no player/src/exfat_repair.c); in flags, next to -I vendor/fatfs (now only ffconf.h):
flags += ['-I' + str(FATFS)]
```

- `player/vendor/fatfs/` keeps only `ffconf.h`, with
  `#define GBASD_FF_FAST_EXFAT_LOOKUP 1`, `#define GBASD_FF_FSIZE32 1`,
  `#define GBASD_FF_OPEN_ENTRY 1` added; delete its `ff.c`, `ff.h`,
  `ffunicode.c`, `diskio.h`, and `player/src/exfat_repair.c/.h`.
- The objects keep their names (`ff`, `ffunicode`, `exfat_repair`), so the
  `THUMB` set in build.py and the link order work as before.

### Wiring the large-card helpers

`alloc_hint.c` is in `fatfs/` (a Butano app compiles the folder; gbamp3:
add it to `FATFS_SRC` and to the `THUMB` set, like `exfat_repair`). One
call after mounting (after `exfat_repair_dir`), with the app's own folder:
the one its saves go to. It reads that folder's entries (not its
sub-folders) and starts FatFs' free-cluster search after the highest
cluster one of them uses (see `alloc_hint.h`). Nothing else changes: the
search still goes round the card when nothing is free there.

```cpp
// Butano apps (C++): alloc_hint.h has extern "C"
#include "alloc_hint.h"
if (cart_sd_init() || f_mount(&_fatfs, "0:", 1) != FR_OK) return StoreResult::IO_ERROR;
repair_folders();                       // exfat_repair_dir, as now
gbasd_alloc_hint(&_fatfs, "/gbawriter");
```

| App | Where | Path |
|---|---|---|
| gbaplanner | `src/app/sd.cpp` `start()`, instead of `planner::core_alloc_hint` | `"/gbaplanner"` (its saves; or `SYS_DIR` if the state files there are written most) |
| gbawriter | `src/writer_storage.cpp` `Storage::init()`, after `repair_folders()` | `_root` (`/gbawriter`) |
| gbavocab | `src/vocab_file_io.cpp`, after `f_mount` succeeds | `"/gbavocab"` |
| gbareader | `src/reader_file.cpp`, after `f_mount` | `"/gbareader"` |
| gbamp3 | `player/src/main.c`, after `library_repair_dir(LIBRARY_DIR)` | `LIBRARY_DIR` (`0:/gbamp3/GBAMP3.SYS`: its index and state files) |

```c
/* gbamp3 (C): fs is static in storage.c, so pass NULL */
#include "alloc_hint.h"
(void)gbasd_alloc_hint(0, LIBRARY_DIR);
```

The folder may not exist yet (first start): then it does nothing. Cost:
one read of the folder (2 sectors for the kit's /LARGE, 3 ms in the models;
32 entries per sector), no writes, no static RAM, 152 bytes of stack plus
`f_opendir`'s; code 948 bytes Thumb -O2 (Butano), 784 bytes Thumb -Os
(gbamp3's `THUMB` set), 1876 bytes ARM -O3.

And in `ffconf.h`, for faster new folders on large clusters (change 8):

```c
#define GBASD_FF_MULTI_BUF       4                                  /* 2 KiB */
#define GBASD_FF_MULTI_BUF_ATTR  __attribute__((section(".sbss")))  /* Butano: EWRAM (gbamp3: leave it out) */
```

### Calling exfat_repair_dir

```c
#include "exfat_repair.h"      /* C++: extern "C" is in the header */

/* 1. After mounting, before anything touches the app's folders (also before f_mkdir): */
if (f_mount(&fs, "", 1) == FR_OK) {
    exfat_repair_dir(&fs, "/myapp/data", 1);  /* repairs "/", "/myapp", "/myapp/data" */
    f_mkdir("/myapp");
}

/* 2. An operation in such a folder fails with FR_INT_ERR: repair, retry once. */
FRESULT r = f_open(&fil, "/myapp/data/x.txt", FA_READ);
if (r == FR_INT_ERR && exfat_repair_dir(&fs, "/myapp/data", 1) > 0)
    r = f_open(&fil, "/myapp/data/x.txt", FA_READ);
```

Close (or sync) the files of that folder first; not from an interrupt. On FAT
volumes it returns 0 and touches nothing. Cost: one read pass over the
folder (no writes on a sound folder), `fs->win` only, about 360 bytes of
stack, about 1.9 KB of Thumb code. See `exfat_repair.h`.

## Tests

`sh tests/fatfs/run.sh` (CI job `fatfs`; needs Linux, gcc, exfatprogs,
dosfstools, mtools, and prints SKIP for parts whose tools are missing), with
the switches off and on:

- `tests/fatfs/exfat_repair/`: the exfat_repair host test (360 cases of
  sets torn at every offset and cut point; fsck.exfat checked). An app
  runs it with its own configuration: `FFCONF=include/ffconf.h sh
  gbasd/tests/fatfs/exfat_repair/run.sh`.
- `tests/fatfs/bitmap_fuzz.py`: the exFAT free-cluster search and count
  (change 6) on RAM disks formatted by `f_mkfs` (512-byte to 4 KiB
  clusters, cluster counts that are not a multiple of 8 or 32, bitmaps of
  1 to 25 sectors), the bitmap overwritten with fill patterns (random,
  fragmented, all used but one cluster or one run at sector / word / byte
  edges and at the end, free only at the end, full, empty; the bits past
  the last cluster random) and the hint set anywhere (also invalid); then
  `f_getfree`, `f_write` of K clusters, `f_expand` (opt 1 and 0), and
  `f_getfree` while the window holds an open file's bitmap changes. Each
  build (R0.15's code; the fast path with the window only, with 3- and
  8-sector buffers) is checked against a model, and the fast builds
  against R0.15: same results, same card image, same sector writes in the
  same order (only `f_getfree`'s new hint and R0.15's wrap past the last
  cluster differ; the fuzz must reach the wrap).
- `tests/fatfs/stretch_cut.py`: exFAT folder growth, a cut after every
  sector write, the folder fragmented and contiguous.
- `tests/fatfs/growth_cut.py`: folder growth on FAT12, FAT16, FAT32 and
  exFAT (512-byte and 1-4 KB clusters, the free space holding old data), a
  cut after every sector write; fsck.fat / fsck.exfat may report only the
  leftovers listed under change 4, and mtools `mdir` (FAT) or
  `exfat_read.py` (exFAT) must list exactly the old or the new entries, as
  FatFs does, which then grows the folder further. On exFAT a new entry
  block over two sectors can be left half written; `exfat_repair_dir` runs
  first, as in the apps. With `GBASD_FF_FAT_STRETCH_FIX 0` this test fails
  on every FAT type (`--unfixed`, run by run.sh).
- `tests/fatfs/remove_cut.py`: delete and rename of files with long names
  on FAT12, FAT16, FAT32 (512-byte and 1-4 KB clusters) and exFAT: a
  22-character name (3 entries) and a 250-character name (21 entries, up to
  three sectors) at every offset in a sector (0-15), in the root folder and
  in a sub-folder; `f_unlink`, `f_rename` in the same folder and to another
  folder; a cut after every sector write. After each cut mtools `mdir`
  (FAT) or `exfat_read.py` (exFAT) and FatFs list the file under its old
  name, its new name, or (rename, R0.15's critical section) both, never an
  8.3 alias; the file reads back; fsck.fat / fsck.exfat may report only
  the leftovers listed under change 5 (exFAT: as in growth_cut, and
  `exfat_repair_dir` first); FatFs then creates, renames and deletes files
  in both folders and fsck is checked again. With
  `GBASD_FF_FAT_REMOVE_ORDER_FIX 0` it fails on every FAT type
  (`--unfixed`, run by run.sh) with 8.3 aliases listed. exFAT runs as a
  no-regression check (sub-folder only; with 512-byte clusters a 225-character
  name, see the script).
- `tests/exfat_kit/`: the exFAT card-tool kit's self-test (see its README).
- `tests/large_cards/test_large_cards.py --no-emu`: sparse cards of 60000
  MiB to 2 TiB − 8 MiB (exFAT with 128 / 256 / 512 KiB clusters, FAT32 32 GiB
  and 2 TiB). FatFs with `diskio.c` and the SuperCard driver mounts each,
  reads files at the far end, writes, renames and deletes near the end and
  mounts again, in the configurations off, on and `FF_FS_EXFAT 0`. See
  `docs/large-cards.md`, also for the apps' emulator tests on these cards.
- `tests/fatfs/equivalence.py`: the comparison above (SKIP without the app
  checkouts).

## Licence

FatFs is by ChaN, under the FatFs licence (a BSD-style licence, kept in the
header of every FatFs file and quoted in `CREDITS.md`). The gbaSD changes
and `exfat_repair` and `alloc_hint` are GPL-3.0-or-later like the rest of gbaSD; the FatFs
licence allows this, provided its notice is kept.

## Fixed: 8.3 alias after a cut during delete / rename

On FAT12/16/32 a power cut while a file with a long name was deleted or
renamed could leave the file visible under its 8.3 alias (e.g.
`ADIARY~1.TXT`). Fixed by change 5; plan and background:
[plans/fat-lfn-alias-powercut.md](plans/fat-lfn-alias-powercut.md).
