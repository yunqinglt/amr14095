#ifndef AMR_USB_MOUSE_H
#define AMR_USB_MOUSE_H

#include "gesture.h"

bool mouse_usb_init(void);
bool mouse_usb_poll(uint32_t tick);
void mouse_usb_push(struct mouse_motion motion);
void mouse_usb_tap(uint8_t button);
uint32_t mouse_usb_status(void);

#endif
