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

#ifdef __cplusplus
}
#endif

#endif // USB_HOST_H
