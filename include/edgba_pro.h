/* EverDrive GBA Pro: files on its SD card and its clock. See edgba_pro.c.
 * Command protocol from gba-pro-pub by krikzz (MIT licence, Copyright (c)
 * 2025 krikzz). Copyright (C) 2026 halimj. Part of gbaSD, GPL-3.0-or-later. */
#ifndef EDGBA_PRO_H
#define EDGBA_PRO_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* edpro_detect() results */
#define EDPRO_NONE    0  /* not an EverDrive GBA Pro */
#define EDPRO_READY   1  /* it is, and its files can be used */
#define EDPRO_NO_CARD 2  /* it is, but the SD card (or its cart RAM) did not answer */

/* 1 after edpro_detect() said EDPRO_READY: FatFs' f_ functions (fatfs/ff.c
 * built with GBASD_EVERDRIVE_PRO=1) then go to the cart's own file system. */
extern unsigned edpro_on;

unsigned edpro_detect(void);

/* The cart's clock: 7 bytes as a Seiko S-3511 gives them, all BCD: year,
 * month, day, 0, hour (24 h), minute, second. 0 on success. */
unsigned edpro_clock(uint8_t bcd[7]);
unsigned edpro_set_clock(const uint8_t bcd[7]);

/* What fatfs/ff.c calls on the Pro (as FatFs' own functions). */
#ifdef FF_DEFINED
void edpro_mount(FATFS *fs);
FRESULT edpro_f_flush(void);
FRESULT edpro_f_open(FIL *fp, const TCHAR *path, BYTE mode);
FRESULT edpro_f_read(FIL *fp, void *buff, UINT btr, UINT *br);
FRESULT edpro_f_write(FIL *fp, const void *buff, UINT btw, UINT *bw);
FRESULT edpro_f_sync(FIL *fp);
FRESULT edpro_f_close(FIL *fp);
FRESULT edpro_f_lseek(FIL *fp, FSIZE_t ofs);
FRESULT edpro_f_truncate(FIL *fp);
FRESULT edpro_f_stat(const TCHAR *path, FILINFO *fi);
FRESULT edpro_f_opendir(DIR *dp, const TCHAR *path);
FRESULT edpro_f_readdir(DIR *dp, FILINFO *fi);
FRESULT edpro_f_closedir(DIR *dp);
FRESULT edpro_f_unlink(const TCHAR *path);
FRESULT edpro_f_mkdir(const TCHAR *path);
FRESULT edpro_f_rename(const TCHAR *from, const TCHAR *to);
#if GBASD_FF_OPEN_ENTRY
FRESULT edpro_f_open_entry(FIL *fp, const DIR *parent, const FILINFO *fno);
FRESULT edpro_f_opendir_entry(DIR *dp, const DIR *parent, const FILINFO *fno);
#endif
#endif

#ifdef __cplusplus
}
#endif
#endif
