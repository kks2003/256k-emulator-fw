#ifndef USB_HOST_H
#define USB_HOST_H

#include <stdbool.h>
#include <stdint.h>
#include "ff.h"

#ifdef __cplusplus
extern "C" {
#endif

void init_usb_host(void);
void usb_host_poll(void);
bool usb_is_drive_mounted(void);

// Counts while Core 0 is alive (main loop, waiting for the pendrive); Core 1
// watches it, see draw_core0_stall() in main.c
extern volatile uint32_t core0_heartbeat;

#ifdef __cplusplus
}
#endif

#endif // USB_HOST_H
