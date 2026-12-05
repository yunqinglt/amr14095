#include <assert.h>
#include <string.h>

#include "driver.h"
#include "gesture.h"

struct transaction {
    uint8_t tx[10];
    unsigned tx_size, rx_size;
};

static uint32_t fake_transfer(void *context, uint8_t address, const uint8_t *tx,
                              unsigned tx_size, volatile uint8_t *rx, unsigned rx_size)
{
    const struct transaction *expected = context;
    assert(address == 0x2c);
    assert(tx_size == expected->tx_size && rx_size == expected->rx_size);
    if (tx_size) assert(memcmp(tx, expected->tx, tx_size) == 0);
    if (rx_size == 30) {
        const uint8_t descriptor[30] = {0x1e, 0, 0, 1, 0xdb, 1, 0x21, 0,
            0x24, 0, 27, 0, 0x25, 0, 0x11, 0, 0x22, 0, 0x23, 0, 0x11, 9, 0x88, 0x52};
        for (unsigned i = 0; i < rx_size; ++i) rx[i] = descriptor[i];
    } else if (rx_size) {
        for (unsigned i = 0; i < rx_size; ++i) rx[i] = 0;
        if (rx_size == AMR_INPUT_SIZE) rx[2] = AMR_TOUCH_INPUT_ID;
    }
    return 0;
}

static void driver_test(void)
{
    struct transaction steps[] = {
        {{0x20, 0}, 2, 30}, {{0x22, 0, 0, 8}, 4, 0},
        {{0x22, 0, 0, 1}, 4, 0}, {{0x22, 0, 0, 8}, 4, 0},
        {{0x21, 0}, 2, 475},
        {{0x22, 0, 0x33, 3, 0x23, 0, 4, 0, 3, 3}, 10, 0},
        {{0x22, 0, 0x35, 3, 0x23, 0, 4, 0, 5, 3}, 10, 0},
        {{0}, 0, 27},
    };
    uint8_t scratch[AMR_REPORT_DESCRIPTOR_SIZE];
    struct amr_bus bus = {.transfer = fake_transfer};
    for (unsigned step = 0; step < AMR_BOOT_STEPS; ++step) {
        bus.context = &steps[step];
        assert(amr_boot_step(&bus, step, scratch) == 0);
    }
    bus.context = &steps[AMR_BOOT_STEPS];
    assert(amr_read_input(&bus, scratch) == 0);
    assert(amr_classify_input(scratch, false).kind == AMR_INPUT_IDLE);
    struct amr_input input = amr_classify_input(scratch, true);
    assert(input.kind == AMR_INPUT_REPORT && input.id == AMR_TOUCH_INPUT_ID);
    assert(input.fixed_length && input.length == 27 && scratch[0] == 0);
    memset(scratch, 0xa5, AMR_INPUT_SIZE);
    assert(amr_classify_input(scratch, true).kind == AMR_INPUT_PADDING);
}

static struct mouse_motion contact(struct gesture *state, uint32_t ms, int x, int y, bool down)
{
    const uint8_t frame[AMR_INPUT_SIZE] = {27, 0, 4,
        down ? 3 : 1, x & 255, x >> 8, y & 255, y >> 8, [25] = 1};
    return gesture_feed(state, frame, ms * 8000);
}

static void tap(struct gesture *state, uint32_t ms)
{
    for (unsigned i = 0; i < 3; ++i) contact(state, ms + 20 * i, 700, 500, true);
    contact(state, ms + 60, 700, 500, false);
}

static void gesture_test(void)
{
    struct gesture shorter, longer;
    struct amr_button_profile buttons = {923, 36, 935, 1000, 150};
    struct amr_settings settings = amr_default_settings;
    settings.repeat_10ms = 30;
    gesture_init(&shorter, settings, buttons);
    gesture_init(&longer, amr_default_settings, buttons);

    tap(&shorter, 0);
    tap(&longer, 0);
    assert(gesture_idle(&shorter, 96 * 8000) == 1);
    assert(gesture_idle(&longer, 96 * 8000) == 1);
    contact(&shorter, 410, 700, 500, true);
    contact(&longer, 410, 700, 500, true);
    assert(contact(&shorter, 430, 725, 500, true).buttons == 0);
    struct mouse_motion dragging = contact(&longer, 430, 725, 500, true);
    assert(dragging.buttons == 1 && dragging.dx > 0);
    assert(contact(&longer, 460, 725, 500, false).buttons == 0);

    gesture_init(&longer, amr_default_settings, buttons);
    tap(&longer, 0);
    assert(gesture_idle(&longer, 96 * 8000) == 1);
    tap(&longer, 100);
    assert(gesture_idle(&longer, 196 * 8000) == 1);
    assert(gesture_idle(&longer, 197 * 8000) == 0);
}

int main(void)
{
    driver_test();
    gesture_test();
}
