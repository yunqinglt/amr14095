#ifndef AMR_SETTINGS_H
#define AMR_SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

enum {
    AMR_NATURAL_SCROLL = 1u << 0,
    AMR_TAP_LEFT = 1u << 1,
    AMR_TAP_RIGHT = 1u << 2,
    AMR_HORIZONTAL_SCROLL = 1u << 3,
    AMR_TAP_DRAG = 1u << 4,
    AMR_SETTING_FLAGS = 0x1f,
};

struct amr_settings {
    uint8_t pointer_percent;
    uint8_t acceleration_tenths;
    uint8_t scroll_step;
    uint8_t flags;
    uint8_t repeat_10ms;
};

extern const struct amr_settings amr_default_settings;
bool amr_settings_valid(struct amr_settings settings);

#endif
