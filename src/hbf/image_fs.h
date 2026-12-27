#ifndef IMAGE_FS_H
#define IMAGE_FS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

// The files inside a .DSK image (raw sectors in memory), for the Commander:
// VT-DOS disks (FAT12, with folders) and UPM disks (CP/M 2.2, 720 kB only).
// Every changed sector is reported, so that only those are written back.

typedef struct {
    uint8_t *img;
    uint32_t size;
    void (*changed)(uint32_t lba);
    bool upm;
    // FAT12, in sectors
    uint32_t fat_at, fat_len, fats, root_at, root_entries, data_at, per_cluster, clusters;
    uint32_t folder;            // first cluster of the folder shown, 0: root
} image_fs_t;

typedef struct {
    char name[13];              // "NAME.EXT"
    bool dir;
    uint32_t size;
    uint32_t at;                // place of the directory entry in the image
    uint32_t start;             // FAT: first cluster
} image_file_t;

const char *image_fs_open(image_fs_t *fs, uint8_t *img, uint32_t size, void (*changed)(uint32_t lba));
// Next file of the folder; *pos = 0 at the start
bool image_fs_next(image_fs_t *fs, uint32_t *pos, image_file_t *f);
bool image_fs_get(image_fs_t *fs, uint32_t at, image_file_t *f);   // by its `at`
uint32_t image_fs_free(image_fs_t *fs);                            // bytes
// Copies up to n bytes (0: the end or a bad disk)
size_t image_fs_read(image_fs_t *fs, const image_file_t *f, uint32_t pos, uint8_t *dst, size_t n);
size_t image_fs_write(image_fs_t *fs, const image_file_t *f, uint32_t pos, const uint8_t *src, size_t n);
// Makes the file with its full size; the data follows with image_fs_write.
// `name` is a long UTF-8 name, f->name is what became of it.
const char *image_fs_create(image_fs_t *fs, const char *name, uint32_t size, uint16_t date, uint16_t time, image_file_t *f);
const char *image_fs_delete(image_fs_t *fs, const image_file_t *f);
// The DOS must see that the disk is not as it was (VT-DOS: another volume number)
void image_fs_new_id(image_fs_t *fs, uint32_t id);

// Sector of a new, empty 720 kB disk
#define IMAGE_FS_NEW_SECTORS 1440
void image_fs_blank_sector(bool upm, uint32_t lba, uint32_t id, uint8_t *dst);

#endif
