#ifndef AMR_GESTURE_H
#define AMR_GESTURE_H

#include <stdbool.h>
#include <stdint.h>
#include "driver.h"
#include "settings.h"

struct mouse_motion {
    int16_t dx, dy, wheel, pan;
    uint8_t buttons;
};

struct touch_point {
    int16_t x, y;
    uint8_t id;
};

struct tap_gesture {
    struct touch_point start[2];
    struct touch_point last_tap;
    uint32_t first_tick, pair_tick, lift_tick, release_tick, last_contact_tick;
    uint32_t last_tap_tick;
    uint8_t count, held_ids, samples, pair_samples, pending;
    bool blocked, moved, saw_contact, can_repeat;
};

struct amr_button_profile {
    uint16_t split_x, deadband_x, min_y, lookback_ms, pending_ms;
};

struct gesture {
    struct amr_settings settings;
    struct amr_button_profile button_profile;
    struct touch_point previous[2];
    struct touch_point drag_origin;
    struct tap_gesture tap;
    uint32_t last_tick, button_tick, single_since;
    uint32_t drag_tick, last_drag_tick;
    int16_t rest_x, rest_y, scroll_x[2], scroll_y[2];
    uint8_t count, buttons, recent_button, scroll_axis;
    bool scroll_latched, physical_down, pending_button;
    bool drag_candidate, dragging;
};

void gesture_init(struct gesture *state, struct amr_settings settings,
                  struct amr_button_profile button_profile);
// Timestamps use a wrapping 8 MHz timebase (8 ticks per microsecond).
// The frame is a touch report with a normalized length header.
struct mouse_motion gesture_feed(struct gesture *state, const uint8_t frame[AMR_INPUT_SIZE],
                                 uint32_t tick);
uint8_t gesture_idle(struct gesture *state, uint32_t tick);
void gesture_set_settings(struct gesture *state, struct amr_settings settings);
uint8_t gesture_buttons(const struct gesture *state);

#endif
