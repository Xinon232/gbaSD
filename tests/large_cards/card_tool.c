/* Host tool of the large-card kit: fills, writes and inspects whole SD card
 * images (MBR + one FAT32 or exFAT partition, as card.py makes them) with
 * gbaSD's FatFs. The image is read and written with pread / pwrite, so a
 * sparse image stays sparse: only what is written takes disk space.
 *   card_tool IMG info                 "fs=exfat|fat32 cluster=BYTES clusters=N free=N
 *                                       part_lba=N data_lba=N card_sectors=N"
 *   card_tool IMG fill LEAVE_BYTES     contiguous filler files in the hidden folder
 *                                      /LARGEFILL (one on exFAT, as many as needed
 *                                      below 4 GiB each on FAT32) over all the free
 *                                      space but the last LEAVE_BYTES (in clusters): what is
 *                                      written next goes to the end of the card. No
 *                                      data is written (f_expand), the image stays sparse
 *   card_tool IMG unfill               delete the filler (its clusters become free again)
 *   card_tool IMG mkdir PATH           make a folder (parents too; an existing one is fine)
 *   card_tool IMG put HOSTFILE PATH    write a file (replaces it)
 *   card_tool IMG puttree HOSTDIR PATH copy a folder tree into PATH
 *   card_tool IMG get PATH HOSTFILE    read a file ("-": stdout)
 *   card_tool IMG ls PATH              "D|F SIZE LBA NAME" per entry (LBA: first sector of
 *                                      its data on the card, 0 when it has none)
 *   card_tool IMG tree PATH            "D|F SIZE LBA PATH" for everything under PATH
 *   card_tool IMG rm PATH...           delete files or empty folders
 *   card_tool IMG mv PATH NEWPATH      rename / move
 * Exit 3 when a path does not exist, 1 on any other error, 2 on bad arguments.
 * gbaSD, GPL-3.0-or-later. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define DIR SYS_DIR   /* FatFs has its own DIR */
#include <dirent.h>
#undef DIR
#include "ff.h"
#include "diskio.h"

static int img_fd = -1;
static off_t img_size;
DSTATUS disk_initialize(BYTE d) { return d ? STA_NOINIT : 0; }
DSTATUS disk_status(BYTE d) { return d ? STA_NOINIT : 0; }
DRESULT disk_read(BYTE d, BYTE *b, LBA_t s, UINT n) {
    if (d || ((off_t)s + n) * 512 > img_size) return RES_ERROR;
    return pread(img_fd, b, (size_t)n * 512, (off_t)s * 512) == (ssize_t)n * 512 ? RES_OK : RES_ERROR;
}
DRESULT disk_write(BYTE d, const BYTE *b, LBA_t s, UINT n) {
    if (d || ((off_t)s + n) * 512 > img_size) return RES_ERROR;
    return pwrite(img_fd, b, (size_t)n * 512, (off_t)s * 512) == (ssize_t)n * 512 ? RES_OK : RES_ERROR;
}
DRESULT disk_ioctl(BYTE d, BYTE c, void *b) {
    (void)d;
    if (c == CTRL_SYNC) return RES_OK;
    if (c == GET_SECTOR_COUNT) { *(LBA_t *)b = (LBA_t)(img_size / 512); return RES_OK; }
    if (c == GET_SECTOR_SIZE) { *(WORD *)b = 512; return RES_OK; }
    if (c == GET_BLOCK_SIZE) { *(DWORD *)b = 1; return RES_OK; }
    return RES_PARERR;
}
DWORD get_fattime(void) { return (DWORD)(46 << 25 | 1 << 21 | 1 << 16); }

static FATFS fs;
#define FILL_DIR "0:/LARGEFILL"
static void die(const char *what, const char *path, FRESULT r) {
    fprintf(stderr, "card_tool: %s %s: FatFs error %d\n", what, path, (int)r);
    exit(r == FR_NO_FILE || r == FR_NO_PATH ? 3 : 1);
}
static void vol(char *out, const char *p) { snprintf(out, 1024, "0:%s%s", p[0] == '/' ? "" : "/", p); }
static unsigned long long cluster_bytes(void) { return (unsigned long long)fs.csize * 512u; }
static unsigned long long lba_of(DWORD clst) { return clst >= 2 ? (unsigned long long)fs.database + (unsigned long long)(clst - 2) * fs.csize : 0; }

static void mkdirs(const char *path) {
    char v[1024], *s;
    vol(v, path);
    for (s = v + 3;; s++) {
        if (*s == '/' || !*s) {
            char c = *s;
            *s = 0;
            if (strlen(v) > 3) {
                FILINFO fi;
                if (f_stat(v, &fi) != FR_OK) { FRESULT r = f_mkdir(v); if (r) die("mkdir", v, r); }
            }
            *s = c;
            if (!c) break;
        }
    }
}

static void put(const char *host, const char *path) {
    char v[1024];
    vol(v, path);
    FILE *in = fopen(host, "rb");
    if (!in) { perror(host); exit(1); }
    static FIL f;
    FRESULT r = f_open(&f, v, FA_WRITE | FA_CREATE_ALWAYS);
    if (r) die("create", v, r);
    static char buf[1 << 20];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        UINT w;
        r = f_write(&f, buf, (UINT)n, &w);
        if (r || w != n) die("write", v, r ? r : FR_DENIED);
    }
    fclose(in);
    if ((r = f_close(&f))) die("close", v, r);
}

static int by_name(const struct dirent **a, const struct dirent **b) { return strcmp((*a)->d_name, (*b)->d_name); }
static void puttree(const char *host, const char *path) {
    mkdirs(path);
    struct dirent **e;
    int n = scandir(host, &e, 0, by_name);
    if (n < 0) { perror(host); exit(1); }
    for (int i = 0; i < n; i++) {
        const char *name = e[i]->d_name;
        if (strcmp(name, ".") && strcmp(name, "..")) {
            char h[1024], p[1024];
            struct stat st;
            snprintf(h, sizeof h, "%s/%s", host, name);
            snprintf(p, sizeof p, "%s/%s", strcmp(path, "/") ? path : "", name);
            if (stat(h, &st)) { perror(h); exit(1); }
            if (S_ISDIR(st.st_mode)) puttree(h, p);
            else put(h, p);
        }
        free(e[i]);
    }
    free(e);
}

static void get(const char *path, const char *host) {
    char v[1024];
    vol(v, path);
    static FIL f;
    FRESULT r = f_open(&f, v, FA_READ);
    if (r) die("open", v, r);
    FILE *out = strcmp(host, "-") ? fopen(host, "wb") : stdout;
    if (!out) { perror(host); exit(1); }
    static char buf[65536];
    for (;;) {
        UINT got;
        if ((r = f_read(&f, buf, sizeof buf, &got))) die("read", v, r);
        if (!got) break;
        if (fwrite(buf, 1, got, out) != got) { perror(host); exit(1); }
    }
    f_close(&f);
    if (out == stdout ? fflush(out) : fclose(out)) { perror(host); exit(1); }
}

/* First cluster of a file or folder (0: none). */
static DWORD first_cluster(const char *v, int is_dir) {
    FRESULT r;
    DWORD c;
    if (is_dir) {
        DIR d;
        if ((r = f_opendir(&d, v))) die("opendir", v, r);
        c = d.obj.sclust;
        f_closedir(&d);
    } else {
        static FIL f;
        if ((r = f_open(&f, v, FA_READ))) die("open", v, r);
        c = f.obj.sclust;
        f_close(&f);
    }
    return c;
}

static void list(const char *path, int recurse) {
    char v[1024];
    vol(v, path);
    FILINFO fi;
    if (strlen(v) > 3) {
        FRESULT r = f_stat(v, &fi);
        if (r) die("stat", v, r);
        if (!(fi.fattrib & AM_DIR)) {
            printf("F %llu %llu %s\n", (unsigned long long)fi.fsize, lba_of(first_cluster(v, 0)), recurse ? path : fi.fname);
            return;
        }
    }
    DIR d;
    FRESULT r = f_opendir(&d, v);
    if (r) die("opendir", v, r);
    while ((r = f_readdir(&d, &fi)) == FR_OK && fi.fname[0]) {
        char p[1024], pv[1024];
        snprintf(p, sizeof p, "%s/%s", strcmp(path, "/") ? path : "", fi.fname);
        vol(pv, p);
        int is_dir = (fi.fattrib & AM_DIR) != 0;
        printf("%c %llu %llu %s\n", is_dir ? 'D' : 'F', is_dir ? 0ull : (unsigned long long)fi.fsize,
               lba_of(first_cluster(pv, is_dir)), recurse ? p : fi.fname);
        if (recurse && is_dir) list(p, 1);
    }
    if (r) die("readdir", v, r);
    f_closedir(&d);
}

static void fill(unsigned long long leave) {
    DWORD nfree;
    FATFS *pfs;
    FRESULT r;
    if ((r = f_getfree("0:", &nfree, &pfs))) die("getfree", "0:", r);
    unsigned long long cl = cluster_bytes(), keep = (leave + cl - 1) / cl;
    if (keep >= nfree) { fprintf(stderr, "card_tool: fill: only %lu clusters free\n", (unsigned long)nfree); exit(1); }
    unsigned long long left = nfree - keep;
    /* FAT32: each file below 4 GiB. */
    unsigned long long most = fs.fs_type == FS_EXFAT ? left : 0xFFFFFFFFull / cl;
    FILINFO fi;
    if (f_stat(FILL_DIR, &fi) != FR_OK) {
        if ((r = f_mkdir(FILL_DIR))) die("mkdir", FILL_DIR, r);
        if ((r = f_chmod(FILL_DIR, AM_HID | AM_SYS, AM_HID | AM_SYS))) die("chmod", FILL_DIR, r);
    }
    for (unsigned k = 0; left; k++) {
        char v[64];
        snprintf(v, sizeof v, FILL_DIR "/FILL%04u.BIN", k);
        if (f_stat(v, &fi) == FR_OK) continue;
        unsigned long long n = left < most ? left : most;
        static FIL f;
        if ((r = f_open(&f, v, FA_WRITE | FA_CREATE_NEW))) die("create", v, r);
        if ((r = f_expand(&f, (FSIZE_t)(n * cl), 1))) die("expand", v, r);
        if ((r = f_close(&f))) die("close", v, r);
        left -= n;
    }
}

static void unfill(void) {
    DIR d;
    FILINFO fi;
    FRESULT r = f_opendir(&d, FILL_DIR);
    if (r == FR_NO_FILE || r == FR_NO_PATH) return;
    if (r) die("opendir", FILL_DIR, r);
    char names[4096][16];
    unsigned n = 0;
    while ((r = f_readdir(&d, &fi)) == FR_OK && fi.fname[0] && n < 4096) snprintf(names[n++], 16, "%.12s", fi.fname);
    if (r) die("readdir", FILL_DIR, r);
    f_closedir(&d);
    for (unsigned i = 0; i < n; i++) {
        char v[64];
        snprintf(v, sizeof v, FILL_DIR "/%s", names[i]);
        if ((r = f_unlink(v))) die("rm", v, r);
    }
    if ((r = f_unlink(FILL_DIR))) die("rm", FILL_DIR, r);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: card_tool IMG info|fill|unfill|mkdir|put|puttree|get|ls|tree|rm|mv ARGS\n");
        return 2;
    }
    img_fd = open(argv[1], O_RDWR);
    if (img_fd < 0) { perror(argv[1]); return 1; }
    img_size = lseek(img_fd, 0, SEEK_END);
    FRESULT r = f_mount(&fs, "0:", 1);
    if (r) die("mount", argv[1], r);
    const char *c = argv[2];
    char v[1024], w[1024];
    vol(v, argc > 3 ? argv[3] : "/");
    if (!strcmp(c, "info") && argc == 3) {
        DWORD n;
        FATFS *f;
        if ((r = f_getfree("0:", &n, &f))) die("getfree", argv[1], r);
        printf("fs=%s cluster=%llu clusters=%lu free=%lu part_lba=%llu data_lba=%llu card_sectors=%llu\n",
               fs.fs_type == FS_EXFAT ? "exfat" : fs.fs_type == FS_FAT32 ? "fat32" : "fat", cluster_bytes(),
               (unsigned long)(fs.n_fatent - 2), (unsigned long)n, (unsigned long long)fs.volbase,
               (unsigned long long)fs.database, (unsigned long long)(img_size / 512));
    }
    else if (!strcmp(c, "fill") && argc == 4) fill(strtoull(argv[3], 0, 0));
    else if (!strcmp(c, "unfill") && argc == 3) unfill();
    else if (!strcmp(c, "mkdir") && argc == 4) mkdirs(argv[3]);
    else if (!strcmp(c, "put") && argc == 5) put(argv[3], argv[4]);
    else if (!strcmp(c, "puttree") && argc == 5) puttree(argv[3], argv[4]);
    else if (!strcmp(c, "get") && argc == 5) get(argv[3], argv[4]);
    else if (!strcmp(c, "ls") && argc == 4) list(argv[3], 0);
    else if (!strcmp(c, "tree") && argc == 4) list(argv[3], 1);
    else if (!strcmp(c, "rm") && argc >= 4) for (int i = 3; i < argc; i++) { vol(v, argv[i]); if ((r = f_unlink(v))) die("rm", v, r); }
    else if (!strcmp(c, "mv") && argc == 5) { vol(w, argv[4]); if ((r = f_rename(v, w))) die("rename", v, r); }
    else { fprintf(stderr, "card_tool: bad command or arguments: %s\n", c); return 2; }
    if ((r = f_unmount("0:"))) die("unmount", argv[1], r);
    if (close(img_fd)) { perror(argv[1]); return 1; }
    return 0;
}
