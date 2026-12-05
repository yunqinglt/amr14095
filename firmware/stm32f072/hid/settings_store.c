#include "settings_store.h"

#include <libopencm3/stm32/flash.h>
#include <stddef.h>
#include <string.h>

struct amr_settings amr_active_settings;
struct amr_settings amr_saved_settings;

extern const uint8_t _settings_page0, _settings_page1;
static const uint8_t *const pages[] = {&_settings_page0, &_settings_page1};

enum { committed = 0x4153, record_version = 2, original_size = 4 };

struct record {
    uint16_t marker, version;
    uint32_t generation;
    uint8_t original_settings[original_size];
    uint32_t checksum;
    uint16_t repeat_10ms, reserved;
};

static int8_t current_page;
static uint32_t generation;

static uint32_t checksum(const struct record *r)
{
    const uint8_t *bytes = (const uint8_t *)r + offsetof(struct record, generation);
    uint32_t hash = 2166136261u;
    for (unsigned i = 0; i < sizeof r->generation + sizeof r->original_settings; ++i)
        hash = (hash ^ bytes[i]) * 16777619u;
    if (r->version == record_version) hash = (hash ^ r->repeat_10ms) * 16777619u;
    return hash;
}

static bool read_settings(const struct record *r, struct amr_settings *out)
{
    if (r->marker != committed || (r->version != 1 && r->version != record_version) ||
        r->checksum != checksum(r)) return false;
    struct amr_settings settings = amr_default_settings;
    memcpy(&settings, r->original_settings, sizeof r->original_settings);
    if (r->version == record_version) {
        if (r->repeat_10ms > UINT8_MAX) return false;
        settings.repeat_10ms = r->repeat_10ms;
    }
    if (!amr_settings_valid(settings)) return false;
    *out = settings;
    return true;
}

void amr_settings_init(void)
{
    current_page = -1;
    generation = 0;
    amr_saved_settings = amr_default_settings;
    for (unsigned i = 0; i < 2; ++i) {
        const struct record r = *(const volatile struct record *)pages[i];
        struct amr_settings settings;
        if (read_settings(&r, &settings) &&
            (current_page < 0 || (int32_t)(r.generation - generation) > 0)) {
            current_page = i;
            generation = r.generation;
            amr_saved_settings = settings;
        }
    }
    amr_active_settings = amr_saved_settings;
}

bool amr_settings_save(struct amr_settings settings)
{
    if (!amr_settings_valid(settings)) return false;
    const uint8_t *saved = (const uint8_t *)&amr_saved_settings;
    const uint8_t *requested = (const uint8_t *)&settings;
    bool same = true;
    for (unsigned i = 0; i < sizeof settings; ++i) same &= saved[i] == requested[i];
    if (same) return true;

    unsigned page = current_page == 0 ? 1 : 0;
    uint32_t address = (uintptr_t)pages[page];
    struct record data = {.marker = committed, .version = record_version,
                          .generation = generation + 1, .repeat_10ms = settings.repeat_10ms};
    memcpy(data.original_settings, &settings, sizeof data.original_settings);
    data.checksum = checksum(&data);
    const uint8_t *bytes = (const uint8_t *)&data;
    flash_unlock();
    flash_clear_pgerr_flag();
    flash_clear_wrprterr_flag();
    flash_erase_page(address);
    bool ok = !(FLASH_SR & (FLASH_SR_PGERR | FLASH_SR_WRPRTERR));
    for (unsigned i = 2; ok && i < sizeof data; i += 2) {
        uint16_t value = bytes[i] | (bytes[i + 1] << 8);
        flash_program_half_word(address + i, value);
        ok = *(volatile const uint16_t *)(address + i) == value &&
             !(FLASH_SR & (FLASH_SR_PGERR | FLASH_SR_WRPRTERR));
    }
    // Keep the previous page valid until the new record has been verified.
    if (ok) {
        flash_program_half_word(address, committed);
        ok = !(FLASH_SR & (FLASH_SR_PGERR | FLASH_SR_WRPRTERR));
    }
    flash_lock();
    const struct record written = *(const volatile struct record *)pages[page];
    struct amr_settings verified;
    if (!ok || !read_settings(&written, &verified)) return false;
    current_page = page;
    generation = data.generation;
    amr_saved_settings = settings;
    return true;
}
