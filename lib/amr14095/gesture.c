#include "gesture.h"

enum {
    ticks_per_ms = 8000,
    frame_gap = 120 * ticks_per_ms,
    scroll_exit_delay = 24 * ticks_per_ms,
    idle_release = 2000 * ticks_per_ms,
    max_delta = 280,
    pointer_scale = 256,
    scroll_start = 24,
    tap_min = 55 * ticks_per_ms,
    tap_max = 190 * ticks_per_ms,
    tap_join = 55 * ticks_per_ms,
    tap_overlap = 12 * ticks_per_ms,
    tap_lift_gap = 50 * ticks_per_ms,
    tap_quiet = 36 * ticks_per_ms,
    tap_start_quiet = 75 * ticks_per_ms,
    tap_radius = 24,
    tap_motion_slop = 12,
    repeat_radius = 48,
    drag_min = 16 * ticks_per_ms,
    drag_idle = 350 * ticks_per_ms,
};

enum { scroll_none, scroll_horizontal, scroll_vertical };

static int magnitude(int value)
{
    return value < 0 ? -value : value;
}

static int16_t accumulate(int16_t *remainder, int value, int scale)
{
    int sum = *remainder + value;
    *remainder = sum % scale;
    return sum / scale;
}

static int distance(int x, int y)
{
    x = magnitude(x);
    y = magnitude(y);
    return x > y ? x : y;
}

static int pointer_gain(const struct amr_settings *settings, int dx, int dy, uint32_t elapsed)
{
    // Q8 gain. Keep precise motion below 1 raw unit/ms and cap the boost at 6.
    unsigned ms = elapsed / ticks_per_ms;
    if (ms < 4) ms = 4;
    unsigned speed = (unsigned)distance(dx, dy) * 16u / ms;
    int ramp = speed <= 16 ? 0 : speed >= 96 ? 80 : (int)speed - 16;
    int boost = settings->acceleration_tenths - 10;
    int gain = 64 + ramp * 64 * boost / 800;
    return gain * settings->pointer_percent / 100;
}

static int16_t add_scroll_credit(int16_t credit, int delta, int limit)
{
    int value = credit + delta;
    if (value > limit) return limit;
    if (value < -limit) return -limit;
    return value;
}

static int common_motion(const int16_t credit[2])
{
    if (credit[0] > 0 && credit[1] > 0)
        return credit[0] < credit[1] ? credit[0] : credit[1];
    if (credit[0] < 0 && credit[1] < 0)
        return credit[0] > credit[1] ? credit[0] : credit[1];
    return 0;
}

static void scroll(struct gesture *state, const struct touch_point points[2],
                   struct mouse_motion *result)
{
    int wheel_step = state->settings.scroll_step;
    int limit = 2 * wheel_step;
    // Keep a little motion credit per finger so reports may update them in turn.
    for (unsigned i = 0; i < 2; ++i) {
        state->scroll_x[i] = add_scroll_credit(state->scroll_x[i],
                                               points[i].x - state->previous[i].x, limit);
        state->scroll_y[i] = add_scroll_credit(state->scroll_y[i],
                                               points[i].y - state->previous[i].y, limit);
    }
    int x = magnitude(common_motion(state->scroll_x));
    int y = magnitude(common_motion(state->scroll_y));
    if (state->scroll_axis == scroll_none) {
        if ((state->settings.flags & AMR_HORIZONTAL_SCROLL) &&
            x >= scroll_start && 2 * x >= 3 * y) state->scroll_axis = scroll_horizontal;
        else if (y >= scroll_start && 2 * y >= 3 * x) state->scroll_axis = scroll_vertical;
        else return;
    }
    int16_t *credit = state->scroll_axis == scroll_horizontal ? state->scroll_x : state->scroll_y;
    int steps = common_motion(credit) / wheel_step;
    if (!steps) return;
    for (unsigned i = 0; i < 2; ++i) credit[i] -= steps * wheel_step;
    if (state->settings.flags & AMR_NATURAL_SCROLL) steps = -steps;
    if (state->scroll_axis == scroll_horizontal) result->pan = steps;
    else result->wheel = -steps;
    state->scroll_latched = true;
}

static bool track_tap(struct tap_gesture *tap, const struct touch_point points[2],
                      unsigned active, unsigned released, bool empty, uint32_t tick,
                      uint8_t settings_flags)
{
    unsigned ids = 0;
    for (unsigned i = 0; i < active; ++i) ids |= 1u << points[i].id;
    unsigned lifted = tap->held_ids & ~ids;
    if (lifted && !empty && (lifted & released) != lifted) return false;
    if (!active) {
        bool lifted_together = lifted && (lifted & (lifted - 1));
        bool pair_released = tap->pair_samples >= 2 && tick - tap->pair_tick >= tap_overlap &&
            (lifted_together || tick - tap->lift_tick <= tap_lift_gap);
        bool still_enough = tap->count == 1 ? !tap->moved : pair_released;
        unsigned flag = tap->count == 1 ? AMR_TAP_LEFT : AMR_TAP_RIGHT;
        if (tap->count && (settings_flags & flag) && tick - tap->first_tick >= tap_min &&
            tick - tap->first_tick <= tap_max && tap->samples >= 3 &&
            still_enough) {
            tap->pending = tap->count;
            tap->release_tick = tick;
        }
        tap->count = tap->held_ids = 0;
        return true;
    }
    if (!tap->count) {
        tap->first_tick = tick;
        tap->samples = tap->pair_samples = 0;
        tap->moved = false;
    }
    if (tick - tap->first_tick > tap_max) return false;
    if (lifted) {
        if (tap->pair_samples < 2 || tick - tap->pair_tick < tap_overlap) return false;
        tap->lift_tick = tick;
    }
    for (unsigned i = 0; i < active; ++i) {
        const struct touch_point point = points[i];
        unsigned j = 0;
        while (j < tap->count && tap->start[j].id != point.id) ++j;
        if (j == tap->count) {
            if (j == 2 || lifted || tick - tap->first_tick > tap_join) return false;
            tap->start[tap->count++] = point;
        } else if (!(tap->held_ids & (1u << point.id))) {
            return false;
        }
        if (distance(point.x - tap->start[j].x, point.y - tap->start[j].y) > tap_radius)
            return false;
    }
    if (active == 2) {
        if (!tap->pair_samples) tap->pair_tick = tick;
        if (tap->pair_samples < 255) ++tap->pair_samples;
    }
    tap->held_ids = ids;
    if (tap->samples < 255) ++tap->samples;
    return true;
}

static uint8_t click_region(const struct amr_button_profile *profile, struct touch_point point)
{
    if (point.y < profile->min_y) return 0;
    if (point.x < profile->split_x - profile->deadband_x) return 1;
    if (point.x > profile->split_x + profile->deadband_x) return 2;
    return 0;
}

static void classify_click(struct gesture *state, uint32_t tick, bool down,
                           unsigned count, uint8_t side)
{
    if (!down) {
        state->buttons = 0;
        state->pending_button = false;
        if (state->physical_down || count) {
            state->recent_button = side;
            state->button_tick = tick;
        }
    } else if (!state->physical_down) {
        if (count) state->buttons = side;
        else if (tick - state->button_tick <= state->button_profile.lookback_ms * ticks_per_ms)
            state->buttons = state->recent_button;
        state->pending_button = !count && !state->buttons;
        state->button_tick = tick;
        state->recent_button = 0;
    } else if (state->pending_button) {
        if (tick - state->button_tick > state->button_profile.pending_ms * ticks_per_ms)
            state->pending_button = false;
        else if (count) {
            state->buttons = side;
            state->pending_button = false;
        }
    }
    state->physical_down = down;
}

struct mouse_motion gesture_feed(struct gesture *state, const uint8_t frame[AMR_INPUT_SIZE],
                                 uint32_t tick)
{
    struct mouse_motion result = {.buttons = gesture_buttons(state)};
    if (frame[0] != AMR_INPUT_SIZE || frame[1] != 0 || frame[2] != AMR_TOUCH_INPUT_ID || frame[25] > 4) {
        state->tap.blocked = true;
        state->tap.can_repeat = false;
        state->tap.pending = 0;
        return result;
    }

    struct touch_point points[2];
    unsigned active = 0, tips = 0, trusted = 0;
    unsigned ids = 0, released = 0;
    uint8_t side = 0;
    for (unsigned i = 3; i < 23; i += 5) {
        unsigned flags = frame[i];
        if (flags & 2u) ++tips;
        if (!(flags & 1u)) continue;
        struct touch_point point = {
            .x = (int16_t)(frame[i + 1] | (frame[i + 2] << 8)),
            .y = (int16_t)(frame[i + 3] | (frame[i + 4] << 8)),
            .id = (flags >> 2) & 7u,
        };
        unsigned id_bit = 1u << point.id;
        if (point.x < 0 || point.x > 1818 || point.y < 0 || point.y > 1234 || (ids & id_bit)) {
            state->tap.blocked = true;
            state->tap.can_repeat = false;
            state->tap.pending = 0;
            return result;
        }
        ids |= id_bit;
        uint8_t region = click_region(&state->button_profile, point);
        side = trusted == 0 || side == region ? region : 0;
        ++trusted;
        if (flags & 2u) {
            if (active < 2) points[active] = point;
            ++active;
        } else released |= id_bit;
    }

    bool down = (frame[26] & 1u) != 0;
    bool physical_click = down || state->physical_down;
    classify_click(state, tick, down, frame[25], trusted == frame[25] ? side : 0);
    result.buttons = state->buttons;

    uint32_t elapsed = tick - state->last_tick;
    bool gap = elapsed > frame_gap;
    if (!tips || gap) {
        state->count = 0;
        state->scroll_latched = false;
    }
    state->last_tick = tick;
    bool reliable = tips == active && active <= frame[25] && active <= 2;
    if (!reliable) active = 0;
    if (active == 1) {
        if (state->count != 1 || points[0].id != state->previous[0].id)
            state->single_since = tick;
        if (tick - state->single_since >= scroll_exit_delay)
            state->scroll_latched = false;
    }
    if (active == 2 && points[0].id > points[1].id) {
        struct touch_point first = points[0];
        points[0] = points[1];
        points[1] = first;
    }
    bool continuous = active != 0 && active == state->count;
    for (unsigned i = 0; i < active && continuous; ++i) {
        continuous = points[i].id == state->previous[i].id &&
                     magnitude(points[i].x - state->previous[i].x) <= max_delta &&
                     magnitude(points[i].y - state->previous[i].y) <= max_delta;
    }
    struct tap_gesture *tap = &state->tap;
    if (tips || physical_click || !reliable) tap->pending = 0;
    bool new_contact = active && !tap->count;
    // A confirmed tap can be followed sooner by one nearby finger. Other contacts
    // still have to pass the ordinary recontact guard.
    bool repeat = new_contact && active == 1 && tap->can_repeat &&
                  tick - tap->last_tap_tick <= state->settings.repeat_10ms * 10u * ticks_per_ms &&
                  distance(points[0].x - tap->last_tap.x, points[0].y - tap->last_tap.y)
                      <= repeat_radius;
    if (new_contact || physical_click || !reliable)
        tap->can_repeat = false;
    if (active != 1 || physical_click || points[0].id != state->drag_origin.id) {
        state->drag_candidate = false;
        state->dragging = false;
    }
    if (repeat && !tap->blocked && !physical_click &&
        (state->settings.flags & AMR_TAP_DRAG)) {
        state->drag_candidate = true;
        state->drag_origin = points[0];
        state->drag_tick = tick;
    } else if (state->drag_candidate && !continuous) {
        state->drag_candidate = false;
    }
    bool drag_started = state->drag_candidate && tick - state->drag_tick >= drag_min &&
        distance(points[0].x - state->drag_origin.x, points[0].y - state->drag_origin.y)
            >= tap_motion_slop;
    if (drag_started) {
        state->drag_candidate = false;
        state->dragging = true;
        tap->pending = 0;
        tap->blocked = true;
    }
    if (state->dragging) state->last_drag_tick = tick;
    result.buttons = gesture_buttons(state);
    bool rapid_recontact = new_contact && !repeat && tap->saw_contact &&
                           tick - tap->last_contact_tick < tap_start_quiet;
    if (physical_click || !reliable || (gap && tap->held_ids) ||
        rapid_recontact ||
        (!tap->blocked && !track_tap(tap, points, active, released, frame[25] == 0, tick,
                                      state->settings.flags))) {
        tap->blocked = true;
    }
    if (tips || down) {
        tap->saw_contact = true;
        tap->last_contact_tick = tick;
    }
    if (tap->blocked && !tips && !down) {
        tap->blocked = false;
        tap->count = tap->held_ids = 0;
    }

    if (!continuous) state->rest_x = state->rest_y = 0;
    if (!continuous || physical_click) {
        state->scroll_axis = scroll_none;
        for (unsigned i = 0; i < 2; ++i) state->scroll_x[i] = state->scroll_y[i] = 0;
    }
    if (continuous && active == 1 && (!state->scroll_latched || state->buttons)) {
        int dx = points[0].x - state->previous[0].x;
        int dy = points[0].y - state->previous[0].y;
        int gain = pointer_gain(&state->settings, dx, dy, elapsed);
        if (drag_started) {
            dx = points[0].x - state->drag_origin.x;
            dy = points[0].y - state->drag_origin.y;
        } else if (state->drag_candidate) {
            dx = dy = 0;
        } else if ((state->settings.flags & AMR_TAP_LEFT) &&
            !tap->blocked && tap->count == 1 && !tap->moved) {
            dx = points[0].x - tap->start[0].x;
            dy = points[0].y - tap->start[0].y;
            tap->moved = distance(dx, dy) >= tap_motion_slop;
            if (!tap->moved) dx = dy = 0;
        }
        result.dx = accumulate(&state->rest_x, dx * gain, pointer_scale);
        result.dy = accumulate(&state->rest_y, dy * gain, pointer_scale);
    } else if (continuous && active == 2 && !physical_click) {
        scroll(state, points, &result);
    }
    state->count = active;
    for (unsigned i = 0; i < active; ++i) state->previous[i] = points[i];
    return result;
}

uint8_t gesture_idle(struct gesture *state, uint32_t tick)
{
    if (state->tap.can_repeat && tick - state->tap.last_tap_tick >
        state->settings.repeat_10ms * 10u * ticks_per_ms)
        state->tap.can_repeat = false;
    if (state->dragging && tick - state->last_drag_tick >= drag_idle)
        state->dragging = false;
    if (tick - state->last_tick > idle_release && state->physical_down) {
        state->buttons = 0;
        state->physical_down = false;
        state->pending_button = false;
        state->recent_button = 0;
    }
    if (state->tap.pending && tick - state->tap.release_tick >= tap_quiet) {
        uint8_t button = state->tap.pending;
        state->tap.pending = 0;
        state->tap.can_repeat = button == 1;
        state->tap.last_tap = state->tap.start[0];
        state->tap.last_tap_tick = state->tap.release_tick;
        return button;
    }
    return 0;
}

uint8_t gesture_buttons(const struct gesture *state)
{
    return state->buttons | (state->dragging ? 1 : 0);
}

void gesture_init(struct gesture *state, struct amr_settings settings,
                  struct amr_button_profile button_profile)
{
    *state = (struct gesture){.settings = amr_settings_valid(settings) ? settings : amr_default_settings,
                              .button_profile = button_profile};
}

void gesture_set_settings(struct gesture *state, struct amr_settings settings)
{
    if (!amr_settings_valid(settings)) return;
    state->settings = settings;
    bool in_contact = state->count || state->tap.held_ids || state->tap.blocked;
    state->tap = (struct tap_gesture){.blocked = in_contact};
    state->count = 0;
    state->rest_x = state->rest_y = 0;
    state->scroll_latched = false;
    state->drag_candidate = state->dragging = false;
    state->scroll_axis = scroll_none;
    for (unsigned i = 0; i < 2; ++i) state->scroll_x[i] = state->scroll_y[i] = 0;
}
