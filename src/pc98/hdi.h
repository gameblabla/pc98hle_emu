#ifndef PC98_HDI_H
#define PC98_HDI_H
#include "types.h"
#include <stddef.h>
#include <stdio.h>

#define HDI_MAX_FILES 4096
#define HDI_MAX_PATH 128

typedef struct {
    char path[HDI_MAX_PATH];
    u8 attr;
    u16 cluster;
    u32 size;
    /* Non-NULL only for host-directory fallback files.  Files inside an HDI
       are streamed from the image using cluster chains and are not cached. */
    u8 *data;
    u32 cap;      /* bytes allocated at data; written files live in RAM */
} HDIFile;

typedef struct {
    FILE *fp;
    char image_path[512];
    size_t image_size;
    u32 base;
    u16 bps;
    u8 spc;
    u16 reserved;
    u8 fats;
    u16 root_entries;
    u16 spf;
    u32 root_off;
    u32 data_off;
    u32 fat_off;
    u32 fat_size;
    u32 total_sectors;
    u8 fat12;
    u8 *fat;
    int count;
    HDIFile files[HDI_MAX_FILES];
} HDI;

int hdi_mount(HDI *h, const char *path);
void hdi_unmount(HDI *h);
HDIFile *hdi_find(HDI *h, const char *dos_path);
int hdi_has_dir(HDI *h, const char *dos_path);
int hdi_read_file(HDI *h, const HDIFile *f, u32 pos, u8 *dst, u32 len);
int hdi_read_file_all(HDI *h, const HDIFile *f, u8 **out, u32 *out_len);
HDIFile *hdi_create(HDI *h, const char *dos_path);
int hdi_write_file(HDI *h, HDIFile *f, u32 pos, const u8 *src, u32 len);
int hdi_search(HDI *h, const char *pattern, int from);
void hdi_list(HDI *h);
#endif
