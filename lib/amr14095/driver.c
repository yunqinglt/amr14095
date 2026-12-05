#include "driver.h"

enum { command_register = 0x22, data_register = 0x23 };

const uint16_t amr_boot_delay_ms[AMR_BOOT_STEPS] = {0, 60, 100, 60, 0, 0, 0};

static uint32_t transfer(const struct amr_bus *bus, const uint8_t *tx, unsigned tx_size,
                         volatile uint8_t *rx, unsigned rx_size)
{
    return bus->transfer(bus->context, AMR_I2C_ADDRESS, tx, tx_size, rx, rx_size);
}

static uint32_t read_register(const struct amr_bus *bus, uint8_t address,
                              volatile uint8_t *out, unsigned size)
{
    const uint8_t bytes[] = {address, 0};
    return transfer(bus, bytes, sizeof bytes, out, size);
}

uint32_t amr_hid_command(const struct amr_bus *bus, uint8_t opcode)
{
    const uint8_t bytes[] = {command_register, 0, 0, opcode};
    return transfer(bus, bytes, sizeof bytes, 0, 0);
}

uint32_t amr_get_report(const struct amr_bus *bus, uint8_t type, uint32_t id,
                        volatile uint8_t *out, unsigned size)
{
    if (!id || id >= 15 || size < 3) return 1;
    const uint8_t bytes[] = {command_register, 0, (type << 4) | id, 2, data_register, 0};
    uint32_t status = transfer(bus, bytes, sizeof bytes, out, size);
    if (status) return status;
    unsigned returned_size = out[0] | ((unsigned)out[1] << 8);
    return returned_size >= 3 && returned_size <= size && out[2] == id ? 0 : 8;
}

uint32_t amr_set_feature_byte(const struct amr_bus *bus, uint32_t id, uint8_t value)
{
    if (!id || id >= 15) return 1;
    const uint8_t bytes[] = {command_register, 0, 0x30u | id, 3, data_register, 0, 4, 0, id, value};
    return transfer(bus, bytes, sizeof bytes, 0, 0);
}

uint32_t amr_boot_step(const struct amr_bus *bus, unsigned step, volatile uint8_t *scratch)
{
    switch (step) {
    case 0: {
        uint32_t status = read_register(bus, 0x20, scratch, 30);
        if (status) return status;
        static const uint8_t expected[] = {0x1e, 0, 0, 1, 0xdb, 1, 0x21, 0,
            0x24, 0, 27, 0, 0x25, 0, 0x11, 0, 0x22, 0, 0x23, 0, 0x11, 9, 0x88, 0x52};
        for (unsigned i = 0; i < sizeof expected; ++i)
            if (scratch[i] != expected[i]) return 8;
        return 0;
    }
    case 1:
    case 3: return amr_hid_command(bus, 8);
    case 2: return amr_hid_command(bus, 1);
    case 4: return read_register(bus, 0x21, scratch, AMR_REPORT_DESCRIPTOR_SIZE);
    case 5: return amr_set_feature_byte(bus, AMR_INPUT_MODE_ID, 3);
    case 6: return amr_set_feature_byte(bus, AMR_REPORT_SWITCHES_ID, 3);
    default: return 1;
    }
}

uint32_t amr_read_input(const struct amr_bus *bus, volatile uint8_t out[AMR_INPUT_SIZE])
{
    return transfer(bus, 0, 0, out, AMR_INPUT_SIZE);
}

struct amr_input amr_classify_input(const volatile uint8_t frame[AMR_INPUT_SIZE],
                                    bool irq_asserted)
{
    unsigned length = frame[0] | ((unsigned)frame[1] << 8);
    uint8_t id = frame[2];
    if (length == 0xa5a5u && id == 0xa5u) {
        unsigned i = 3;
        while (i < AMR_INPUT_SIZE && frame[i] == 0xa5u) ++i;
        if (i == AMR_INPUT_SIZE) return (struct amr_input){.kind = AMR_INPUT_PADDING};
    }
    if (!irq_asserted && (length == 0 || length == 0xffffu))
        return (struct amr_input){.kind = AMR_INPUT_IDLE};
    unsigned expected = id == AMR_MOUSE_INPUT_ID ? 6 :
                        id == AMR_TOUCH_INPUT_ID ? AMR_INPUT_SIZE : 0;
    // Some reports assert INT but omit the correct length in the HID header.
    bool fixed = irq_asserted && expected && (length < 3 || length > AMR_INPUT_SIZE);
    if (fixed) length = expected;
    if (length != 0 && (!expected || length != expected))
        return (struct amr_input){.kind = AMR_INPUT_INVALID};
    return (struct amr_input){AMR_INPUT_REPORT, length, id, fixed};
}
