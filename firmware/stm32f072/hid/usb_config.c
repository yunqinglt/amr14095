#include "usb_config.h"
#include "settings_store.h"

#include <libopencm3/usb/cdc.h>
#include <string.h>

enum { control_interface = 1, data_interface = 2 };
enum { notify_ep = 0x82, request_ep = 0x03, response_ep = 0x83, bulk_size = 64 };
enum { legacy_version = 1, current_version = 2, header_size = 6, legacy_size = 4 };
enum { get = 1, apply = 2, save = 3 };
enum { success, invalid_settings, save_failed, unknown_command };

const struct usb_iface_assoc_descriptor amr_config_assoc = {
    .bLength = USB_DT_INTERFACE_ASSOCIATION_SIZE,
    .bDescriptorType = USB_DT_INTERFACE_ASSOCIATION,
    .bFirstInterface = control_interface, .bInterfaceCount = 2,
    .bFunctionClass = USB_CLASS_CDC,
    .bFunctionSubClass = USB_CDC_SUBCLASS_ACM,
    .bFunctionProtocol = USB_CDC_PROTOCOL_NONE,
};

static const uint8_t functional_descriptors[] = {
    5, 0x24, 0, 0x10, 0x01,          // CDC 1.10 header
    5, 0x24, 1, 0, data_interface,   // Call management
    4, 0x24, 2, 2,                  // ACM line coding and control line state
    5, 0x24, 6, control_interface, data_interface,
};

static const struct usb_endpoint_descriptor notification = {
    .bLength = USB_DT_ENDPOINT_SIZE, .bDescriptorType = USB_DT_ENDPOINT,
    .bEndpointAddress = notify_ep, .bmAttributes = USB_ENDPOINT_ATTR_INTERRUPT,
    .wMaxPacketSize = 16, .bInterval = 16,
};

static const struct usb_endpoint_descriptor bulk[] = {
    {
        .bLength = USB_DT_ENDPOINT_SIZE, .bDescriptorType = USB_DT_ENDPOINT,
        .bEndpointAddress = request_ep, .bmAttributes = USB_ENDPOINT_ATTR_BULK,
        .wMaxPacketSize = bulk_size,
    }, {
        .bLength = USB_DT_ENDPOINT_SIZE, .bDescriptorType = USB_DT_ENDPOINT,
        .bEndpointAddress = response_ep, .bmAttributes = USB_ENDPOINT_ATTR_BULK,
        .wMaxPacketSize = bulk_size,
    },
};

const struct usb_interface_descriptor amr_config_control = {
    .bLength = USB_DT_INTERFACE_SIZE, .bDescriptorType = USB_DT_INTERFACE,
    .bInterfaceNumber = control_interface, .bNumEndpoints = 1,
    .bInterfaceClass = USB_CLASS_CDC, .bInterfaceSubClass = USB_CDC_SUBCLASS_ACM,
    .bInterfaceProtocol = USB_CDC_PROTOCOL_NONE, .iInterface = 3,
    .endpoint = &notification, .extra = functional_descriptors,
    .extralen = sizeof functional_descriptors,
};

const struct usb_interface_descriptor amr_config_data = {
    .bLength = USB_DT_INTERFACE_SIZE, .bDescriptorType = USB_DT_INTERFACE,
    .bInterfaceNumber = data_interface, .bNumEndpoints = 2,
    .bInterfaceClass = USB_CLASS_DATA, .endpoint = bulk,
};

static const uint8_t magic[] = {'A', 'M', 'R'};
static uint8_t request[header_size + sizeof(struct amr_settings)];
static uint8_t response[header_size + 2 * sizeof(struct amr_settings)];
static uint8_t request_count, response_size;
static bool enabled, response_pending;
static struct usb_cdc_line_coding line_coding;

static enum usbd_request_return_codes control(usbd_device *dev,
    struct usb_setup_data *req, uint8_t **buf, uint16_t *len,
    usbd_control_complete_callback *complete)
{
    (void)dev;
    (void)complete;
    if (req->wIndex != control_interface) return USBD_REQ_NEXT_CALLBACK;
    if (req->bmRequestType == 0x21 && req->bRequest == USB_CDC_REQ_SET_CONTROL_LINE_STATE &&
        req->wLength == 0) return USBD_REQ_HANDLED;
    if (req->bmRequestType == 0x21 && req->bRequest == USB_CDC_REQ_SET_LINE_CODING &&
        *len == sizeof line_coding) {
        memcpy(&line_coding, *buf, sizeof line_coding);
        return USBD_REQ_HANDLED;
    }
    if (req->bmRequestType == 0xa1 && req->bRequest == USB_CDC_REQ_GET_LINE_CODING) {
        *buf = (uint8_t *)&line_coding;
        if (*len > sizeof line_coding) *len = sizeof line_coding;
        return USBD_REQ_HANDLED;
    }
    return USBD_REQ_NEXT_CALLBACK;
}

static void received(usbd_device *dev, uint8_t endpoint)
{
    uint8_t buffer[bulk_size];
    uint16_t size = usbd_ep_read_packet(dev, endpoint, buffer, sizeof buffer);
    for (unsigned i = 0; i < size && request_count < sizeof request; ++i) {
        uint8_t byte = buffer[i];
        if ((request_count < sizeof magic && byte != magic[request_count]) ||
            (request_count == sizeof magic && byte != legacy_version && byte != current_version)) {
            request_count = byte == magic[0] ? 1 : 0;
        } else request[request_count++] = byte;
        if (request_count == header_size + legacy_size && request[3] == legacy_version)
            break;
    }
}

void amr_usb_config_reset(void)
{
    enabled = response_pending = false;
    request_count = 0;
}

void amr_usb_config_setup(usbd_device *dev)
{
    line_coding = (struct usb_cdc_line_coding){.dwDTERate = 115200, .bDataBits = 8};
    usbd_ep_setup(dev, notify_ep, USB_ENDPOINT_ATTR_INTERRUPT, 16, NULL);
    usbd_ep_setup(dev, request_ep, USB_ENDPOINT_ATTR_BULK, bulk_size, received);
    usbd_ep_setup(dev, response_ep, USB_ENDPOINT_ATTR_BULK, bulk_size, NULL);
    usbd_register_control_callback(dev, USB_REQ_TYPE_CLASS | USB_REQ_TYPE_INTERFACE,
                                   USB_REQ_TYPE_TYPE | USB_REQ_TYPE_RECIPIENT, control);
    enabled = true;
}

bool amr_usb_config_poll(usbd_device *dev)
{
    if (!enabled) return false;
    bool changed = false;
    unsigned payload_size = request[3] == legacy_version ? legacy_size : sizeof(struct amr_settings);
    if (!response_pending && request_count == header_size + payload_size) {
        struct amr_settings candidate = amr_active_settings;
        memcpy(&candidate, request + header_size, payload_size);
        unsigned status = success;
        switch (request[5]) {
        case get:
            break;
        case apply:
        case save:
            if (!amr_settings_valid(candidate)) status = invalid_settings;
            else if (request[5] == save && !amr_settings_save(candidate)) status = save_failed;
            else {
                changed = memcmp(&amr_active_settings, &candidate, sizeof candidate) != 0;
                amr_active_settings = candidate;
            }
            break;
        default:
            status = unknown_command;
        }
        memcpy(response, request, header_size - 1);
        response[5] = status;
        memcpy(response + header_size, &amr_active_settings, payload_size);
        memcpy(response + header_size + payload_size, &amr_saved_settings, payload_size);
        response_size = header_size + 2 * payload_size;
        request_count = 0;
        response_pending = true;
    }
    if (response_pending && usbd_ep_write_packet(dev, response_ep, response, response_size)
                            == response_size)
        response_pending = false;
    return changed;
}
