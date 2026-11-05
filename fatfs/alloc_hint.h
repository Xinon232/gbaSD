/* alloc_hint: starts FatFs' free-cluster search where the app's own files
 * are, after a mount.
 *
 * ---- Why ----------------------------------------------------------------
 * FatFs looks for a free cluster from fs->last_clst on. exFAT stores no such
 * hint on the card (FAT32 does, in FSInfo), so after every mount the first
 * new cluster is looked for from cluster 2: on a nearly full card whose free
 * space is at the end, the whole allocation bitmap is read (2 TiB, 128 KiB
 * clusters: 2 MiB, about 4100 sectors; a minute on a SuperCard). An app's
 * files were written where free space was found before, so free space
 * usually follows them. gbasd_alloc_hint() reads the entries of one folder
 * (the app's own, not its sub-folders) and sets fs->last_clst to the last
 * cluster of the one that ends highest on the card: the folder itself, its
 * files and its sub-folders (exFAT: start cluster plus length when the file
 * is contiguous, else its start cluster; FAT32: start cluster plus size, an
 * estimate). The search then starts there and still goes round the whole
 * card if nothing is free after it: the hint changes where new data goes,
 * never whether it fits.
 *
 * ---- When to call it ----------------------------------------------------
 * Once, right after f_mount() succeeds (after exfat_repair_dir if the app
 * calls it), before the first write:
 *     f_mount(&fs, "", 1);
 *     gbasd_alloc_hint(&fs, "/myapp");
 * It does nothing when FatFs already has a hint (FAT32 with a valid FSInfo,
 * or anything allocated since the mount), on FAT12/16 (at most 4085 / 65525
 * clusters: the search is short anyway), when the folder does not exist or
 * nothing in it has a cluster. Calling it again is harmless.
 *
 * ---- API ----------------------------------------------------------------
 * int gbasd_alloc_hint(FATFS* fs, const TCHAR* path);
 *   path: a folder, as for f_opendir() ("/myapp", "/" for the root).
 *   fs: the mounted volume, or NULL; only used to return 0 at once when the
 *     volume already has a hint (no read at all).
 *   Returns 1 when it set the hint, 0 when it did nothing, or a negative
 *   FRESULT (-FR_DISK_ERR, or what f_opendir returned other than
 *   FR_NO_PATH / FR_NO_FILE).
 *
 * ---- Cost ---------------------------------------------------------------
 *   One read of the folder's sectors (32 entries per sector), plus one FAT
 *   sector per cluster of a folder in a FAT chain, through fs->win (written
 *   back first if dirty, as FatFs does; left valid). No writes, no heap, no
 *   static data. Stack: the DIR object of f_opendir plus about 60 bytes (and
 *   f_opendir's own name buffers with FF_USE_LFN 2). Code: about 520 bytes
 *   of Thumb (arm-none-eabi-gcc -O2), in ROM.
 *   Not reentrant; do not call it while another FatFs call runs.
 *   Needs FatFs R0.15 (it uses FATFS fields: win, winsect, wflag, fatbase,
 *   fsize, n_fats, dirbase, database, csize, n_fatent, fs_type, last_clst,
 *   pdrv). C99, callable from C++ (extern "C" below).
 */
#ifndef GBASD_ALLOC_HINT_H
#define GBASD_ALLOC_HINT_H

#include "ff.h"

#ifdef __cplusplus
extern "C" {
#endif

int gbasd_alloc_hint(FATFS* fs, const TCHAR* path);

#ifdef __cplusplus
}
#endif

#endif
