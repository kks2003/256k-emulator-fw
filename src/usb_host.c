#include "usb_host.h"
#include "hbf/disk_mode.h"
#include "tusb.h"
#include "pio_usb.h"
#include "ff.h"
#include "diskio_usb.h"
#include "lfs.h"
#include "pico/stdlib.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

// DSK / LittleFS symbols required by diskio_usb.c
uint8_t dsk_file_type = 0;
FIL dsk_file_usb;
lfs_file_t dsk_file_lfs;
lfs_t *dsk_lfs_fs = NULL;

// Stub HID callbacks in case HID host is ever linked
__attribute__((weak)) void tuh_hid_mount_cb(uint8_t dev_addr, uint8_t instance, uint8_t const* desc_report, uint16_t desc_len) {
    (void)dev_addr; (void)instance; (void)desc_report; (void)desc_len;
}
__attribute__((weak)) void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t instance) {
    (void)dev_addr; (void)instance;
}
__attribute__((weak)) void tuh_hid_report_received_cb(uint8_t dev_addr, uint8_t instance, uint8_t const* report, uint16_t len) {
    (void)dev_addr; (void)instance; (void)report; (void)len;
}

#define PIN_USB_DM 30
#define PIN_USB_DP 31

static FATFS fatfs_drive;
static volatile bool usb_msc_mounted = false;
static scsi_inquiry_resp_t inquiry_resp;

int usb_printf(const char *fmt, ...) {
    (void)fmt;
    return 0;
}

static bool usb_host_initialized = false;
volatile uint32_t core0_heartbeat = 0;

void init_usb_host(void) {
    if (usb_host_initialized) return;
    usb_host_initialized = true;

    msc_fat_init();

    pio_usb_configuration_t pio_cfg = {
        .pin_dp = PIN_USB_DP,
        .pio_tx_num = 1,
        .sm_tx = 0,
        .tx_ch = 1,
        .pio_rx_num = 1,
        .sm_rx = 1,
        .sm_eop = 2,
        .alarm_pool = NULL,
        .debug_pin_rx = -1,
        .debug_pin_eop = -1,
        .skip_alarm_pool = false,
        .pinout = (PIN_USB_DM < PIN_USB_DP) ? PIO_USB_PINOUT_DMDP : PIO_USB_PINOUT_DPDM
    };

    gpio_init(PIN_USB_DM);
    gpio_init(PIN_USB_DP);
    gpio_set_pulls(PIN_USB_DM, false, false);
    gpio_set_pulls(PIN_USB_DP, false, false);

    tuh_configure(1, TUH_CFGID_RPI_PIO_USB_CONFIGURATION, &pio_cfg);
    tuh_init(1);
}

void usb_host_poll(void) {
    if (!usb_host_initialized) return;
    tuh_task();
}

void main_loop_task(void) {
    core0_heartbeat++;
    disk_mode_service();                    // the TVC may use its disks meanwhile
    tuh_task();
}

// A transfer on the pendrive that does not finish: give up instead of waiting
// for ever (Core 0 stood still, every emulator stayed black until power-off).
// The drive is enumerated again, then the Commander finds it as a new one.
#define USB_TRANSFER_TIMEOUT_MS 3000
bool msc_fat_give_up_cb(uint32_t elapsed_ms) {
    if (!usb_msc_mounted) return true;      // unplugged meanwhile
    if (elapsed_ms < USB_TRANSFER_TIMEOUT_MS) return false;
    pio_usb_host_port_reconnect(0);
    return true;
}

bool usb_is_drive_mounted(void) {
    return usb_msc_mounted;
}

static bool inquiry_complete_cb(uint8_t dev_addr, tuh_msc_complete_data_t const* cb_data) {
    (void)dev_addr;
    (void)cb_data;
    return true;
}

void tuh_msc_mount_cb(uint8_t dev_addr) {
    uint8_t pdrv = msc_map_next_pdrv(dev_addr);
    if (pdrv >= CFG_TUH_DEVICE_MAX) return;

    msc_fat_plug_in(pdrv);
    tuh_msc_inquiry(dev_addr, 0, &inquiry_resp, inquiry_complete_cb, 0);

    char path[3] = "0:";
    path[0] += pdrv;
    if (f_mount(&fatfs_drive, path, 0) == FR_OK) {
        f_chdrive(path);
        usb_msc_mounted = true;
    }
}

void tuh_msc_umount_cb(uint8_t dev_addr) {
    uint8_t pdrv = msc_unmap_pdrv(dev_addr);
    char path[3] = "0:";
    path[0] += pdrv;
    f_mount(NULL, path, 0);
    msc_fat_unplug(pdrv);
    usb_msc_mounted = false;
}
