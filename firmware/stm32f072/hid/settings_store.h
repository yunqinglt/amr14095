#ifndef AMR_SETTINGS_STORE_H
#define AMR_SETTINGS_STORE_H

#include "settings.h"

extern struct amr_settings amr_active_settings;
extern struct amr_settings amr_saved_settings;

void amr_settings_init(void);
bool amr_settings_save(struct amr_settings settings);

#endif
