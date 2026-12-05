#ifndef AMR_USB_CONFIG_H
#define AMR_USB_CONFIG_H

#include <libopencm3/usb/usbd.h>

extern const struct usb_iface_assoc_descriptor amr_config_assoc;
extern const struct usb_interface_descriptor amr_config_control;
extern const struct usb_interface_descriptor amr_config_data;

void amr_usb_config_setup(usbd_device *dev);
void amr_usb_config_reset(void);
bool amr_usb_config_poll(usbd_device *dev);

#endif
