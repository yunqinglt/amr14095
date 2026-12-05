#ifndef AMR14095_DRIVER_H
#define AMR14095_DRIVER_H

#include <stdbool.h>
#include <stdint.h>

enum {
    AMR_I2C_ADDRESS = 0x2c,
    AMR_INPUT_SIZE = 27,
    AMR_MOUSE_INPUT_ID = 1,
    AMR_TOUCH_INPUT_ID = 4,
    AMR_REPORT_DESCRIPTOR_SIZE = 475,
    AMR_BOOT_STEPS = 7,
    AMR_INPUT_MODE_ID = 3,
    AMR_REPORT_SWITCHES_ID = 5,
};

struct amr_bus {
    // Complete the write and read with a repeated START when both lengths are
    // nonzero. Return zero for success, or a platform-specific error.
    uint32_t (*transfer)(void *context, uint8_t address, const uint8_t *tx,
                         unsigned tx_size, volatile uint8_t *rx, unsigned rx_size);
    void *context;
};

extern const uint16_t amr_boot_delay_ms[AMR_BOOT_STEPS];

// scratch must hold AMR_REPORT_DESCRIPTOR_SIZE bytes.
uint32_t amr_boot_step(const struct amr_bus *bus, unsigned step, volatile uint8_t *scratch);
uint32_t amr_hid_command(const struct amr_bus *bus, uint8_t opcode);
uint32_t amr_get_report(const struct amr_bus *bus, uint8_t type, uint32_t id,
                        volatile uint8_t *out, unsigned size);
uint32_t amr_set_feature_byte(const struct amr_bus *bus, uint32_t id, uint8_t value);
uint32_t amr_read_input(const struct amr_bus *bus, volatile uint8_t out[AMR_INPUT_SIZE]);

enum amr_input_kind {
    AMR_INPUT_INVALID,
    AMR_INPUT_IDLE,
    AMR_INPUT_PADDING,
    AMR_INPUT_REPORT,
};

struct amr_input {
    enum amr_input_kind kind;
    uint8_t length, id;
    bool fixed_length;
};

// Interpret the buffer after a successful amr_read_input(). When a bad length
// is repaired, the returned length is corrected and the raw bytes stay intact.
struct amr_input amr_classify_input(const volatile uint8_t frame[AMR_INPUT_SIZE],
                                    bool irq_asserted);

#endif
