#ifndef FDC765_H
#define FDC765_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// NEC uPD765A floppy controller with .DSK disk images (standard "MV - CPC"
// and "EXTENDED CPC DSK" formats), as in the Amstrad CPC 664 / 6128.
// Commands: specify, sense drive status, recalibrate, sense interrupt
// status, seek, read ID, read data / deleted data, write data, format track.
// No timing: the controller is always ready (RQM). Only drive A has a disk.
// Writes change the image in memory (PSRAM), they are not saved.
// -----------------------------------------------------------------------------

typedef struct {
    uint8_t *image;             // .DSK image (NULL: no disk)
    size_t size;
    bool extended;
    int tracks, sides;
    uint32_t track_off[84][2];  // offset of each "Track-Info" block (0: none)

    uint8_t pcn;                // present cylinder (drive A)
    uint8_t cmd[9];
    int cmd_len, cmd_pos;
    uint8_t res[7];
    int res_len, res_pos;
    int phase;                  // 0 command, 1 execution, 2 result
    bool exec_write;            // execution phase direction: CPU -> FDC
    uint8_t *xfer;              // execution phase data pointer
    int xfer_len, xfer_pos;
    uint8_t st0_int;            // pending seek interrupt status (0xFF: none)
    uint8_t cur_r, eot;
    int head;
    uint8_t idx;                // read ID sector index
    uint8_t format_buf[4];
    int format_count;
    bool motor;
} fdc_t;

const char *fdc_insert(fdc_t *f, uint8_t *image, size_t size);
uint8_t fdc_read_status(fdc_t *f);
uint8_t fdc_read_data(fdc_t *f);
void fdc_write_data(fdc_t *f, uint8_t v);

// First sector of a track (for the directory): data pointer, size; NULL if none
const uint8_t *fdc_find_sector(fdc_t *f, int track, int side, uint8_t r, int *len);

#endif // FDC765_H
