#include "usb_mouse.h"
#include "usb_config.h"

#include <libopencm3/stm32/crs.h>
#include <libopencm3/stm32/rcc.h>
#include <libopencm3/stm32/st_usbfs.h>
#include <libopencm3/usb/hid.h>
#include <libopencm3/usb/usbd.h>

#define USB_MOUSE_EP 0x81
#define REPORT_SIZE 5u
#define TICKS_PER_MS 8000u
#define QUEUE_SIZE 16u

static const uint8_t report_descriptor[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, // Mouse, application
    0x09, 0x01, 0xa1, 0x00,             // Pointer, physical
    0x05, 0x09, 0x19, 0x01, 0x29, 0x02, // Two buttons
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02, 0x81, 0x02,
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38, // X, Y, wheel
    0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
    0x05, 0x0c, 0x0a, 0x38, 0x02, 0x95, 0x01, 0x81, 0x06, // AC Pan
    0xc0, 0xc0
};

static const uint8_t hid_descriptor[] = {
    9, USB_HID_DT_HID, 0x11, 0x01, 0, 1, USB_HID_DT_REPORT, sizeof report_descriptor, 0
};

static const struct usb_endpoint_descriptor endpoint = {
    .bLength = USB_DT_ENDPOINT_SIZE,
    .bDescriptorType = USB_DT_ENDPOINT,
    .bEndpointAddress = USB_MOUSE_EP,
    .bmAttributes = USB_ENDPOINT_ATTR_INTERRUPT,
    .wMaxPacketSize = REPORT_SIZE,
    .bInterval = 5,
};
static const struct usb_interface_descriptor mouse_interface = {
    .bLength = USB_DT_INTERFACE_SIZE,
    .bDescriptorType = USB_DT_INTERFACE,
    .bNumEndpoints = 1,
    .bInterfaceClass = USB_CLASS_HID,
    .endpoint = &endpoint,
    .extra = hid_descriptor,
    .extralen = sizeof hid_descriptor,
};
static const struct usb_interface interfaces[] = {
    {.num_altsetting = 1, .altsetting = &mouse_interface},
    {.num_altsetting = 1, .iface_assoc = &amr_config_assoc, .altsetting = &amr_config_control},
    {.num_altsetting = 1, .altsetting = &amr_config_data},
};
static const struct usb_config_descriptor config = {
    .bLength = USB_DT_CONFIGURATION_SIZE,
    .bDescriptorType = USB_DT_CONFIGURATION,
    .bNumInterfaces = 3,
    .bConfigurationValue = 1,
    .bmAttributes = 0x80,
    .bMaxPower = 50,
    .interface = interfaces,
};
static const struct usb_device_descriptor device = {
    .bLength = USB_DT_DEVICE_SIZE,
    .bDescriptorType = USB_DT_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = 0xef,
    .bDeviceSubClass = 2,
    .bDeviceProtocol = 1,
    .bMaxPacketSize0 = 64,
    .idVendor = 0x1209, // pid.codes test identifier for local prototypes.
    .idProduct = 0x0001,
    .bcdDevice = 0x0103,
    .iManufacturer = 1,
    .iProduct = 2,
    .bNumConfigurations = 1,
};
static const char *const strings[] = {"AMR14095", "AMR14095 Touchpad Mouse", "AMR14095 Settings"};

static usbd_device *usb;
static uint8_t control_buffer[128];
static struct mouse_motion queue[QUEUE_SIZE];
static unsigned head, count;
static uint8_t idle_rate, sent_buttons;
static uint32_t last_sent_tick;
static uint32_t sent_reports;
static bool configured, busy;

static void reset_state(void)
{
    configured = busy = false;
    head = count = idle_rate = sent_buttons = 0;
    amr_usb_config_reset();
}

static enum usbd_request_return_codes control(usbd_device *dev, struct usb_setup_data *req,
    uint8_t **buffer, uint16_t *length, usbd_control_complete_callback *complete)
{
    (void)dev;
    (void)complete;
    if (req->wIndex != 0) return USBD_REQ_NEXT_CALLBACK;
    if (req->bmRequestType == 0x81 && req->bRequest == USB_REQ_GET_DESCRIPTOR) {
        unsigned type = req->wValue >> 8;
        if (type == USB_HID_DT_REPORT) {
            *buffer = (uint8_t *)report_descriptor;
            if (*length > sizeof report_descriptor) *length = sizeof report_descriptor;
            return USBD_REQ_HANDLED;
        }
        if (type == USB_HID_DT_HID) {
            *buffer = (uint8_t *)hid_descriptor;
            if (*length > sizeof hid_descriptor) *length = sizeof hid_descriptor;
            return USBD_REQ_HANDLED;
        }
    }
    if (req->bmRequestType == 0x21 && req->bRequest == USB_HID_REQ_TYPE_SET_IDLE &&
        !(req->wValue & 0xff) && !req->wLength) {
        idle_rate = req->wValue >> 8;
        return USBD_REQ_HANDLED;
    }
    if (req->bmRequestType == 0xa1 && req->bRequest == USB_HID_REQ_TYPE_GET_IDLE &&
        !req->wValue && req->wLength == 1) {
        (*buffer)[0] = idle_rate;
        *length = 1;
        return USBD_REQ_HANDLED;
    }
    if (req->bmRequestType == 0xa1 && req->bRequest == USB_HID_REQ_TYPE_GET_REPORT &&
        req->wValue == 0x0100 && req->wLength >= REPORT_SIZE) {
        (*buffer)[0] = sent_buttons;
        for (unsigned i = 1; i < REPORT_SIZE; ++i) (*buffer)[i] = 0;
        *length = REPORT_SIZE;
        return USBD_REQ_HANDLED;
    }
    return USBD_REQ_NEXT_CALLBACK;
}

static void report_sent(usbd_device *dev, uint8_t ep)
{
    (void)dev;
    (void)ep;
    busy = false;
}

static void set_config(usbd_device *dev, uint16_t value)
{
    reset_state();
    if (value != 1) return;
    // PMA addresses must be even, including the endpoint allocated after HID.
    usbd_ep_setup(dev, USB_MOUSE_EP, USB_ENDPOINT_ATTR_INTERRUPT,
                  (REPORT_SIZE + 1u) & ~1u, report_sent);
    usbd_register_control_callback(dev, USB_REQ_TYPE_INTERFACE, USB_REQ_TYPE_RECIPIENT, control);
    amr_usb_config_setup(dev);
    configured = true;
}

bool mouse_usb_init(void)
{
    rcc_osc_on(RCC_HSI48);
    unsigned remaining = 100000;
    while (!rcc_is_osc_ready(RCC_HSI48)) {
        if (!--remaining) return false;
    }
    rcc_set_usbclk_source(RCC_HSI48);
    rcc_periph_clock_enable(RCC_CRS);
    crs_autotrim_usb_enable();
    usb = usbd_init(&st_usbfs_v2_usb_driver, &device, &config,
                    (const char **)strings, sizeof strings / sizeof strings[0],
                    control_buffer, sizeof control_buffer);
    usbd_register_set_config_callback(usb, set_config);
    usbd_register_reset_callback(usb, reset_state);
    return true;
}

static int16_t bounded_sum(int16_t left, int16_t right)
{
    int sum = left + right;
    return sum < -2048 ? -2048 : sum > 2048 ? 2048 : sum;
}

void mouse_usb_push(struct mouse_motion motion)
{
    if (!configured) return;
    if (count) {
        struct mouse_motion *tail = &queue[(head + count - 1) % QUEUE_SIZE];
        if (tail->buttons == motion.buttons) {
            tail->dx = bounded_sum(tail->dx, motion.dx);
            tail->dy = bounded_sum(tail->dy, motion.dy);
            tail->wheel = bounded_sum(tail->wheel, motion.wheel);
            tail->pan = bounded_sum(tail->pan, motion.pan);
            return;
        }
    } else if (sent_buttons == motion.buttons && !motion.dx && !motion.dy &&
               !motion.wheel && !motion.pan) {
        return;
    }
    if (count == QUEUE_SIZE) {
        // Preserve the newest physical button state after host backpressure.
        head = count = 0;
    }
    queue[(head + count++) % QUEUE_SIZE] = motion;
}

void mouse_usb_tap(uint8_t button)
{
    // Queue both button edges together. Each edge will occupy its own HID report.
    if (!configured || count > QUEUE_SIZE - 2) return;
    mouse_usb_push((struct mouse_motion){.buttons = button});
    mouse_usb_push((struct mouse_motion){0});
}

static int8_t mouse_byte(int16_t value)
{
    return value < -127 ? -127 : value > 127 ? 127 : value;
}

bool mouse_usb_poll(uint32_t tick)
{
    if (!usb) return false;
    usbd_poll(usb);
    // libopencm3 can leave an unexpected EP0 OUT latched after stalling it.
    // Discard it so a failed control transfer cannot starve HID and CDC.
    unsigned ep0 = *USB_EP_REG(0);
    if ((ep0 & (USB_EP_RX_CTR | USB_EP_SETUP | USB_EP_RX_STAT)) ==
        (USB_EP_RX_CTR | USB_EP_RX_STAT_STALL))
        USB_CLR_EP_RX_CTR(0);
    bool changed = amr_usb_config_poll(usb);
    if (!configured || busy) return changed;
    struct mouse_motion *motion = count ? &queue[head] : 0;
    if (!motion && (!idle_rate || tick - last_sent_tick < idle_rate * 4u * TICKS_PER_MS))
        return changed;
    uint8_t packet[REPORT_SIZE] = {sent_buttons};
    int8_t dx = 0, dy = 0, wheel = 0, pan = 0;
    if (motion) {
        dx = mouse_byte(motion->dx);
        dy = mouse_byte(motion->dy);
        wheel = mouse_byte(motion->wheel);
        pan = mouse_byte(motion->pan);
        packet[0] = motion->buttons;
        packet[1] = (uint8_t)dx;
        packet[2] = (uint8_t)dy;
        packet[3] = (uint8_t)wheel;
        packet[4] = (uint8_t)pan;
    }
    if (usbd_ep_write_packet(usb, USB_MOUSE_EP, packet, sizeof packet) != sizeof packet)
        return changed;
    busy = true;
    sent_buttons = packet[0];
    last_sent_tick = tick;
    ++sent_reports;
    if (motion) {
        motion->dx -= dx;
        motion->dy -= dy;
        motion->wheel -= wheel;
        motion->pan -= pan;
        if (!motion->dx && !motion->dy && !motion->wheel && !motion->pan) {
            head = (head + 1) % QUEUE_SIZE;
            --count;
        }
    }
    return changed;
}

uint32_t mouse_usb_status(void)
{
    return (usb != 0) | (configured ? 2u : 0u) | ((sent_reports & 0x3fffffffu) << 2);
}
