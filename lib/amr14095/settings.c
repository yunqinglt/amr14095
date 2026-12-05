#include "settings.h"

const struct amr_settings amr_default_settings = {100, 25, 40,
    AMR_TAP_LEFT | AMR_TAP_RIGHT | AMR_HORIZONTAL_SCROLL | AMR_TAP_DRAG, 45};

bool amr_settings_valid(struct amr_settings s)
{
    return s.pointer_percent >= 50 && s.pointer_percent <= 200 &&
           s.acceleration_tenths >= 10 && s.acceleration_tenths <= 40 &&
           s.scroll_step >= 16 && s.scroll_step <= 100 &&
           s.repeat_10ms >= 15 && s.repeat_10ms <= 80 &&
           !(s.flags & ~AMR_SETTING_FLAGS);
}
