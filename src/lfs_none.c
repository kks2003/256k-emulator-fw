// The disk driver shared with the original firmware (lib/fatfs) can also use an
// image file on the card's own LittleFS drive. This firmware only uses the
// pendrive: these take the place of LittleFS and save 12 kB of RAM.
#include "lfs.h"

lfs_soff_t lfs_file_seek(lfs_t *l, lfs_file_t *f, lfs_soff_t o, int w) { (void)l; (void)f; (void)o; (void)w; return LFS_ERR_IO; }
lfs_ssize_t lfs_file_read(lfs_t *l, lfs_file_t *f, void *b, lfs_size_t n) { (void)l; (void)f; (void)b; (void)n; return LFS_ERR_IO; }
lfs_ssize_t lfs_file_write(lfs_t *l, lfs_file_t *f, const void *b, lfs_size_t n) { (void)l; (void)f; (void)b; (void)n; return LFS_ERR_IO; }
int lfs_file_sync(lfs_t *l, lfs_file_t *f) { (void)l; (void)f; return LFS_ERR_IO; }
lfs_soff_t lfs_file_size(lfs_t *l, lfs_file_t *f) { (void)l; (void)f; return LFS_ERR_IO; }
