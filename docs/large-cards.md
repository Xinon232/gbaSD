# Large SD cards (32 GiB to 2 TiB)

Every card the three carts can address has to work: SDHC and SDXC, FAT32
and exFAT, up to 2 TiB (FatFs's 32-bit LBA; SDUC is out of scope). Before
this kit, every test used small images. Nothing caught gbamp3 turning down
a 64 GB SanDisk Ultra (exFAT) in a SuperChis Prime: its own `diskio.c`
rejected block counts above 0x4000000 (32 GiB). Also, the SuperCard model's
CSD said 4 GiB for every SDHC image, so a test could not have caught it.

`tests/large_cards/` makes sparse whole-card images with files at the far
end, and checks them. The cart models serve these images, and gbaSD tests
them on the host and on the emulator.

## The cards

`card.py` makes a whole card: an MBR, then one partition (type 07h exFAT
or 0Ch FAT32) from the first boundary unit to the end of the card, laid out
the way SD cards are formatted.

| Name (`card.py set`) | Size | FS | Cluster | Boundary unit | Partition at | Data at | On disk (filler deleted / kept) |
|---|---|---|---|---|---|---|---|
| exfat-60000m | 60000 MiB | exFAT | 128 KiB | 16 MiB | 32768 | 65536 | 0.4 MiB / 0.4 MiB |
| exfat-64g | 64 GiB | exFAT | 128 KiB | 16 MiB | 32768 | 65536 | 0.4 / 0.4 MiB |
| exfat-128g | 128 GiB | exFAT | 128 KiB | 16 MiB | 32768 | 65536 | 0.4 / 0.5 MiB |
| exfat-256g | 256 GiB | exFAT | 128 KiB | 32 MiB | 65536 | 131072 | 0.4 / 0.6 MiB |
| exfat-512g | 512 GiB | exFAT | 128 KiB | 32 MiB | 65536 | 131072 | 0.4 / 0.9 MiB |
| exfat-1t | 1 TiB | exFAT | 128 KiB | 64 MiB | 131072 | 262144 | 0.4 / 1.4 MiB |
| exfat-2t | 2 TiB − 8 MiB | exFAT | 128 KiB | 64 MiB | 131072 | 327680 | 0.4 / 2.4 MiB |
| exfat-256g-sda | 256 GiB | exFAT | 256 KiB | 32 MiB | 65536 | 131072 | 0.4 / 0.5 MiB |
| exfat-512g-sda | 512 GiB | exFAT | 256 KiB | 32 MiB | 65536 | 131072 | 0.4 / 0.6 MiB |
| exfat-1t-sda | 1 TiB | exFAT | 512 KiB | 64 MiB | 131072 | 262144 | 0.4 / 0.6 MiB |
| exfat-2t-sda | 2 TiB − 8 MiB | exFAT | 512 KiB | 64 MiB | 131072 | 262144 | 0.4 / 0.9 MiB |
| fat32-32g | 32 GiB | FAT32 | 32 KiB | 4 MiB | 8192 | 32768 | 0.4 / 8.3 MiB |
| fat32-2t | 2 TiB − 8 MiB | FAT32 | 64 KiB | 64 MiB | 131072 | 655360 | 0.4 / 256 MiB |

"Partition at" and "Data at" are sectors from the start of the card. "Data
at" is the cluster heap (exFAT) or cluster 2 (FAT32). The disk space is for
the standard tree at the end (`du` of the image). With the filler kept, the
filler's allocation bitmap (exFAT) or its FAT chains (FAT32) take the extra
space. A deleted filler leaves holes again (`fallocate --dig-holes`).

Where the numbers come from:

- **Boundary unit (BU) and the SD Association's cluster sizes.** These
  come from the SD Association's recommendation (SD Specifications Part 2,
  File System Specification), as exfatprogs' `mkfs.exfat(8)` (1.2.2)
  quotes it:

  | Capacity | Cluster | Boundary unit |
  |---|---|---|
  | ≤ 8 MiB | 8 KiB | 8 KiB |
  | ≤ 64 MiB | 16 KiB | 16 KiB |
  | ≤ 256 MiB | 16 KiB | 32 KiB |
  | ≤ 1 GiB | 16 KiB | 64 KiB |
  | ≤ 2 GiB | 32 KiB | 64 KiB |
  | ≤ 32 GiB | 32 KiB | 4 MiB |
  | ≤ 128 GiB | 128 KiB | 16 MiB |
  | ≤ 512 GiB | 256 KiB | 32 MiB |
  | ≤ 2 TiB | 512 KiB | 64 MiB |

  The partition starts at one BU. The exFAT FAT starts half a BU into the
  partition, and so does the cluster heap's alignment (`mkfs.exfat -b
  BU/2`, as its man page tells for SD cards). The FAT32 data area starts
  on a BU: `card.py` picks the reserved sectors for that. `card.py check`
  checks all of this.
- **128 KiB exFAT clusters from 64 GB to 2 TB** (the `exfat-*` cards
  without `-sda`). This is the default of Windows (Microsoft, "Default
  cluster size for NTFS, FAT, and exFAT": 128 KB from 32 GB to 256 TB) and
  of `mkfs.exfat` (128 KiB above 32 GiB). It is also the SD Association's
  size up to 128 GiB. Above 128 GiB the SD Association's table says 256 /
  512 KiB. Which of the two SD Card Formatter writes on a 256 GB+ card
  was not checked here, so the kit makes both (`--layout sda`, the `-sda` cards).
- **Largest SDXC card: 2 TiB − 8 MiB.** The CSD v2 C_SIZE of SDXC goes up
  to 3FFFEFh (SD Physical Layer Specification, CSD version 2.0). (C_SIZE + 1)
  × 512 KiB = 2 199 014 866 944 bytes = 4 294 950 912 sectors, which still
  fits in 32 bits.
- **FAT32 32 GiB**: the SD Association's row for 2–32 GiB (32 KiB, 4 MiB
  BU). A 32 GiB card is a little above SDHC's own maximum, C_SIZE 00FF5Fh
  (≈ 31.9 GiB). FAT32 on the 2 TiB card is not in the SD layout. Users
  format big cards FAT32 with third-party tools for the GBA, so the kit
  makes one: 64 KiB clusters, 33.5 million clusters.

Other cards: `card.py make` takes any size that is a multiple of 512 KiB
(the CSD's unit), above 4 GiB, up to 2 TiB − 8 MiB. It also takes
`--cluster`. With `--fs fat32` it formats with `mkfs.fat`, partition offset
and alignment included. With exFAT it runs `mkfs.exfat -c CLUSTER -b BU/2`
on a sparse partition file, sets the boot sector's PartitionOffset (with
both boot checksums) and copies the result in sparsely.

### Files at the far end

`--end` places the content near the end of the card: `card_tool fill`
takes all the free space but the last `--tail` bytes (default 64 MiB) with
contiguous filler files in the hidden folder `/LARGEFILL`. On exFAT that is
one file; on FAT32, files below 4 GiB each. The filler is made with
`f_expand`, so no data is written. Then the content is written, so it lands
in the last 64 MiB, and the filler is deleted. Without `--keep-fill` the
card is empty except for your files, which sit at LBAs near 2 TiB. With
`--keep-fill` the filler stays, so the card's free space is only at its end
and everything the app writes lands there too. The test below uses that.
The standard tree (`--standard`) is `/LARGE/HELLO.TXT`, `/LARGE/Long file
name at the far end of the card.txt`, `/LARGE/SUB/DATA.BIN` (300000 bytes)
and `/LARGE/DEL.BIN`.

## Using it in an app's emulator tests

From the app's root, with gbaSD in `gbasd/`. The paths are examples.

1. Make the cards with the app's files at the end:

   ```sh
   K=gbasd/tests/large_cards
   python3 $K/card.py make /tmp/app-64g.img  --size 64G --tree tests/card:/ --end
   python3 $K/card.py make /tmp/app-2t.img   --size 2T  --tree tests/card:/ --end --keep-fill
   python3 $K/card.py make /tmp/app-fat.img  --size 32G --fs fat32 --tree tests/card:/ --end
   # all standard sizes at once, each with the app's tree:
   python3 $K/card.py set /tmp/app-cards --tree tests/card:/ --end [--only exfat-64g,exfat-2t,fat32-32g]
   ```

   `--tree HOSTDIR:CARDDIR` copies a folder tree and can be given several
   times. `--put HOSTFILE:CARDPATH` copies one file. `--standard` adds the
   kit's `/LARGE` tree. Every image is sparse: a 2 TiB card takes well under
   1 MiB (FAT32 with the filler kept: 256 MiB). Keep them on a file system
   with sparse files (ext4, xfs, btrfs, tmpfs). Copy them with `cp
   --sparse=always`, never into memory.

2. Run the app's mGBA runner (built with `gbasd/tests/models/*.h` as now)
   on each image, on all three models:

   ```sh
   SD_IMAGE=/tmp/app-64g.img SDHC=1 SD_ALLOW_INDEX_WRITES=1 ./runner-supercard ...
   SD_IMAGE=/tmp/app-64g.img SD_ALLOW_INDEX_WRITES=1 ./runner-omega ...
   SD_IMAGE=/tmp/app-64g.img SD_ALLOW_INDEX_WRITES=1 EZFO_IRQ_HOOK=1 ./runner-omega ...
   SD_IMAGE=/tmp/app-64g.img SDHC=1 SD_ALLOW_INDEX_WRITES=1 ./runner-everdrive ...
   ```

   - SuperCard (`scsd_model.h`) and EverDrive (`edgba_model.h`): an image
     above 4 GiB is always an SDHC/SDXC card (block addressing), even
     without `SDHC`. Its CSD C_SIZE is the image's size, so the ROM sees
     the card's real block count: 134217728 for 64 GiB, 4294950912 for 2 TiB
     − 8 MiB. For images up to 4 GiB nothing changed: SDHC still needs
     `SDHC=1`, and the CSD says 4 GiB (SuperCard) or keeps its fixed value
     (EverDrive). An image above 2 TiB stops the run (exit 48 / 99, SDUC not
     modeled).
   - EZ-Flash Omega (`ezfo_model.h`): the cart takes a 32-bit LBA, and the
     card size never reaches the GBA, so any image works as it is.
   - All three read and write the image file in place with `fseeko`, at any
     LBA. Without `SD_ALLOW_INDEX_WRITES` the SuperCard refuses writes, and
     the Omega and EverDrive keep them in memory. The models' `max_lba` and
     `high_reads` (reads at LBA ≥ 4194304) show how far the ROM read.

3. Judge the card afterwards (no FatFs needed for exFAT reads):

   ```sh
   python3 $K/card.py fsck /tmp/app-64g.img            # fsck.exfat / fsck.fat on the partition
   python3 $K/card.py tool /tmp/app-64g.img tree /APP  # D|F SIZE LBA PATH (LBA: where the data is)
   python3 $K/card.py tool /tmp/app-64g.img get /APP/save.dat out.dat
   python3 $K/card.py check /tmp/app-64g.img           # layout + fsck (+ /LARGE if --standard)
   ```

   ```python
   sys.path.insert(0, 'gbasd/tests/large_cards'); import card
   card.read_independent(img, '/APP/save.dat')   # bytes, without FatFs (exfat_read.py / mtools)
   card.tree(img, '/APP')                        # {path: (is_dir, size, lba)}
   card.fsck(img)                                # 0 = clean
   card.make(img, '2T', fs='exfat', trees=[('tree', 'tests/card', '/')], end=True)
   ```

   The exFAT kit's stand-ins (`gbasd/tests/exfat_kit/bin` first on
   `PATH`, `EXFAT_TOOL` as in its README) also take whole cards. On an
   exFAT card, `mcopy`, `mdir`, `mtype`, `mattrib`, `mdel`, `mren` and
   `fsck.vfat` work as on a bare volume. On a FAT32 card they hand over to
   the real mtools with `IMG@@OFFSET`, and to `fsck.fat` on the partition.
   So an app's existing mtools steps run unchanged on a card made by
   `card.py`. Do not use `mkfs.fat`/`mformat` on such a card: make it with
   `card.py`.

A test each app can add: "boots and lists / plays / opens a file on
exfat-64g … exfat-2t (and the `-sda` ones) and fat32-32g, fat32-2t, on
SuperCard, Omega, Omega with IRQ hook and EverDrive". It makes the cards
with the app's tree at the end (`--keep-fill` where the app writes),
runs its script, checks the screen or the result, and then runs
`card.py fsck` and reads back what the app wrote. Apps that use the
SuperCard CSD (e.g. a "card size" check) see the real block count; feed
them `exfat-2t` to reach 4294950912.

## gbaSD's own test

```sh
python3 tests/large_cards/test_large_cards.py            # all 13 cards, host + emulator (about 2.5 min)
python3 tests/large_cards/test_large_cards.py --quick    # exfat-64g, exfat-2t-sda, fat32-32g, fat32-2t
python3 tests/large_cards/test_large_cards.py --no-emu   # host part only (also run by tests/fatfs/run.sh)
python3 tests/large_cards/test_large_cards.py --only exfat-2t --keep /tmp/cards
```

For each card, made with the standard tree at the end and the filler kept:

1. `card.py check`. The MBR ends at the end of the card, the partition and
   the data area are aligned, FatFs finds the volume where the MBR says.
   fsck is clean, the files are in the last 1 % of the card, and they read
   back right without FatFs (`exfat_read.py`, which now also takes whole
   cards, or mtools). The image takes no more disk space than its
   FAT/bitmap.
2. Host (`host_card.c`). `card_check.c` runs through FatFs, gbaSD's
   `fatfs/diskio.c` and the real SuperCard driver
   (`src/supercard_driver.c`) on a scripted SDHC/SDXC card. That card gives
   a CSD v2 with the image's C_SIZE, uses 32-bit block addresses and does
   pread/pwrite on the sparse file. The FatFs configurations are `off` (the
   Butano apps') and `on` (gbamp3's switches), plus `FF_FS_EXFAT 0` on
   FAT32 cards. The driver's `block_cnt` must equal the image's sectors.
3. Emulator (needs `libmgba-dev` and devkitARM, else SKIP). `rom_main.c` is
   a GBA ROM with gbaSD's `cart_io` (detection, all three drivers), FatFs,
   `diskio.c` and a VBlank interrupt. It runs `card_check.c` on mGBA with
   `emu_runner.c` on the SuperCard (whose CSD block count must be the
   card's), Omega, Omega with the IRQ hook and EverDrive models. Once, the
   SuperCard model of gbaSD 9cc52f8 must fail that check (it gives 8388608
   blocks on 64 GiB).

`card_check.c`, the same code on host and GBA, does this: mount, print the
geometry and free space (on exFAT that scans the whole bitmap), list
`/LARGE` and `/LARGE/SUB`, read the three files in odd-sized pieces and
with a seek near the end, then write a new file of two clusters + 1234
bytes. Because the filler is kept, that file lands at the end of the
card. It then moves and renames the file into `/LARGE/SUB`, deletes
`/LARGE/DEL.BIN`, unmounts, mounts again and checks everything once more.
After each run: `RESULT PASS`, the highest LBA read and written is in the
last 1 % of the card, fsck is clean, the new file reads back right without
FatFs, and `DEL.BIN` is gone.

Needs: Linux, gcc, python3, exfatprogs, dosfstools, mtools (FAT32 reads),
and `fallocate` (util-linux). These are models and host tests, not proof on
real hardware.

## Limits found

- gbaSD library (`src/`, `fatfs/`): no large-card limit. The SuperCard
  driver reads a 22-bit C_SIZE and computes `(C_SIZE + 1) << 10` in 32
  bits. That is exact up to C_SIZE 3FFFEFh (only C_SIZE 3FFFFFh, which no
  SDXC card has, would wrap to 0). All three drivers pass 32-bit block
  addresses (SDHC/SDXC) to the card. `diskio.c` has no size check, and
  `GET_SECTOR_COUNT` is only used by `f_mkfs`.
- Models before this change. The SuperCard model's CSD said 4 GiB (C_SIZE
  8191) for every SDHC image, and the EverDrive model's said about 3.7 GiB
  (unused by gbaSD's driver). Both needed `SDHC=1`; without it, the
  EverDrive model would have taken byte addresses, which wrap above 4 GiB.
  Reads and writes at any LBA already worked from the file without loading
  it into memory, which is why the apps worked on large cards in tests and
  on hardware. Only a size check like gbamp3's could not be tested.
