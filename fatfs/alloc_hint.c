/* alloc_hint: see alloc_hint.h. gbaSD, GPL-3.0-or-later. */
#include "alloc_hint.h"

#if !FF_FS_READONLY

#include "diskio.h"
#if GBASD_EVERDRIVE_PRO
#include "edgba_pro.h"
#endif

#if FF_MAX_SS == FF_MIN_SS
#define AH_SS(fs) ((UINT)FF_MAX_SS)
#else
#define AH_SS(fs) ((UINT)(fs)->ssize)
#endif

static DWORD ah_ld32(const BYTE* p) { return (DWORD)p[0] | (DWORD)p[1] << 8 | (DWORD)p[2] << 16 | (DWORD)p[3] << 24; }

/* fs->win holds sector sect afterwards (a dirty window is written back first, as FatFs' move_window does). */
static int ah_load(FATFS* fs, LBA_t sect) {
  if (fs->winsect == sect) return 0;
  if (fs->wflag) {
    if (disk_write(fs->pdrv, fs->win, fs->winsect, 1) != RES_OK) return -1;
    fs->wflag = 0;
    if (fs->winsect - fs->fatbase < fs->fsize && fs->n_fats == 2) disk_write(fs->pdrv, fs->win, fs->winsect + fs->fsize, 1);
  }
  if (disk_read(fs->pdrv, fs->win, sect, 1) != RES_OK) {
    fs->winsect = (LBA_t)0 - 1;
    return -1;
  }
  fs->winsect = sect;
  return 0;
}

/* The last cluster of an object starting at clst with hi:lo bytes (0: clst), or 0 when clst is not a cluster.
   sh: log2 of the cluster size in bytes (9..25). */
static DWORD ah_end(const FATFS* fs, DWORD clst, DWORD lo, DWORD hi, UINT sh) {
  DWORD n, most;
  if (clst < 2 || clst >= fs->n_fatent) return 0;
  most = fs->n_fatent - clst;
  if (hi >> sh) return clst + most - 1;
  n = hi << (32 - sh) | lo >> sh;
  if (lo & (((DWORD)1 << sh) - 1)) n++;
  if (n > most || (n == 0 && (hi | lo))) n = most; /* n == 0: the rounding wrapped */
  return n ? clst + n - 1 : clst;
}

int gbasd_alloc_hint(FATFS* fs, const TCHAR* path) {
  DIR d;
  DWORD clst, left, best, cs, hops = 0;
  LBA_t sect;
  UINT in_clst = 0, i, sh;
  BYTE ex, contig;
  FSIZE_t len;
  FRESULT r;

#if GBASD_EVERDRIVE_PRO
  if (edpro_on) return 0;
#endif
  if (fs && fs->last_clst >= 2 && fs->last_clst < fs->n_fatent) return 0; /* FatFs has a hint (FSInfo, an allocation) */
  r = f_opendir(&d, path);
  if (r == FR_NO_PATH || r == FR_NO_FILE) return 0;
  if (r != FR_OK) return -(int)r;
  fs = d.obj.fs;
  clst = d.obj.sclust;
  contig = (BYTE)((d.obj.stat & 2) != 0);
  len = d.obj.objsize;
  f_closedir(&d);
  if (fs->last_clst >= 2 && fs->last_clst < fs->n_fatent) return 0;
  if (fs->fs_type != FS_FAT32 && !(FF_FS_EXFAT && fs->fs_type == FS_EXFAT)) return 0; /* FAT12/16: a short search anyway */
  ex = (BYTE)(fs->fs_type != FS_FAT32);
  cs = (DWORD)fs->csize;
  for (sh = 0; ((DWORD)1 << sh) < cs * AH_SS(fs); sh++) {}
  left = 0xFFFFFFFF;
  best = 0;
  if (clst == 0) { /* the root: a FAT chain */
    clst = (DWORD)fs->dirbase;
    contig = 0;
  } else if (ex) {
    best = contig ? ah_end(fs, clst, (DWORD)len, (DWORD)((len >> 16) >> 16), sh) : clst;
    left = (DWORD)((len + AH_SS(fs) - 1) / AH_SS(fs)); /* the folder ends at its data length */
  } else {
    best = clst;
    contig = 0;
  }
  if (clst < 2 || clst >= fs->n_fatent) return 0;
  sect = fs->database + (LBA_t)(clst - 2) * cs;
  while (left) {
    if (ah_load(fs, sect)) return -(int)FR_DISK_ERR;
    for (i = 0; i < AH_SS(fs); i += 32) {
      const BYTE* e = fs->win + i;
      DWORD c = 0;
      if (e[0] == 0) goto done; /* end of the folder */
      if (ex) {
        if (e[0] == 0xC0) { /* a stream extension in use: start cluster, data length (contiguous: all its clusters) */
          int whole = (e[1] & 2) != 0;
          c = ah_end(fs, ah_ld32(e + 20), whole ? ah_ld32(e + 24) : 0, whole ? ah_ld32(e + 28) : 0, sh);
        }
      } else if (e[0] != 0xE5 && e[0] != '.' && (e[11] & 0x3F) != 0x0F && !(e[11] & 0x08)) { /* a file or folder */
        c = ah_end(fs, (DWORD)(e[20] | e[21] << 8) << 16 | (DWORD)(e[26] | e[27] << 8), ah_ld32(e + 28), 0, sh);
      }
      if (c > best) best = c;
    }
    --left;
    if (++in_clst < cs) {
      ++sect;
      continue;
    }
    in_clst = 0;
    if (contig) {
      ++clst;
    } else { /* next cluster from the FAT */
      if (ah_load(fs, fs->fatbase + clst / (AH_SS(fs) / 4))) return -(int)FR_DISK_ERR;
      clst = ah_ld32(fs->win + clst % (AH_SS(fs) / 4) * 4);
      if (!ex) clst &= 0x0FFFFFFF;
      if (++hops >= fs->n_fatent) break;
    }
    if (clst < 2 || clst >= fs->n_fatent) break;
    sect = fs->database + (LBA_t)(clst - 2) * cs;
  }
done:
  if (best < 2) return 0;
  fs->last_clst = best;
  return 1;
}

#else

int gbasd_alloc_hint(FATFS* fs, const TCHAR* path) {
  (void)fs;
  (void)path;
  return 0;
}

#endif
