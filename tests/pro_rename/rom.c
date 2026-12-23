/* TEST ONLY (test.py): renames FROM to TO (read from /job.txt, two lines)
 * with the EverDrive GBA Pro driver; the result goes to `box`. */
#include <string.h>
#include "ff.h"
#include "edgba_pro.h"
volatile unsigned box[4] __attribute__((section(".sbss"))) = {0};
void moved(unsigned done, unsigned files) { box[2] = done; box[3] = files; }
static FATFS fs;
static FIL f;
static char job[600];
int main(void) {
  UINT n = 0;
  FRESULT r = FR_NOT_READY;
  if (edpro_detect() == EDPRO_READY && !(r = f_mount(&fs, "", 1)) && !(r = f_open(&f, "/job.txt", FA_READ))) {
    r = f_read(&f, job, sizeof job - 1, &n);
    f_close(&f);
    char *b = strchr(job, '\n');
    *b++ = 0;
    *strchr(b, '\n') = 0;
    if (!r) r = f_rename(job, b);
  }
  box[1] = r;
  box[0] = 0x600D600D;
  for (;;) { }
}
