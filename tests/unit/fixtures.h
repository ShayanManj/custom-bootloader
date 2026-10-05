/* Test images. */
#ifndef FIXTURES_H
#define FIXTURES_H

#include <string.h>
#include "core/crc.h"
#include "core/image.h"
#include "core/layout.h"
#include "hal/hal.h"

static uint8_t fx_buf[SLOT_SIZE];

/* Recomputes both CRCs of an image held in a buffer. */
static inline void fx_reseal(uint8_t *buf)
{
    image_header_t h;
    memcpy(&h, buf, sizeof h);
    if (h.size <= SLOT_SIZE - IMAGE_APP_OFFSET)
        h.image_crc = crc32_update(0, buf + IMAGE_HEADER_SIZE, h.size);
    h.header_crc = crc32_update(0, &h, IMAGE_HEADER_SIZE - 4);
    memcpy(buf, &h, sizeof h);
}

/* Builds a valid image (header + app_size bytes) for the given slot. */
static inline void fx_make_image(uint8_t *buf, uint32_t app_size, uint32_t version, int slot)
{
    image_header_t h;
    uint32_t sp = RAM_BASE + RAM_SIZE - 0x100u;
    uint32_t pc = (slot_base(slot) + IMAGE_APP_OFFSET + 8u) | 1u;
    uint8_t *app = buf + IMAGE_HEADER_SIZE;

    for (uint32_t i = 0; i < app_size; i++)
        app[i] = (uint8_t)(i * 31u + version);
    memcpy(app, &sp, 4);
    memcpy(app + 4, &pc, 4);

    memset(&h, 0, sizeof h);
    h.magic = IMAGE_MAGIC;
    h.header_version = IMAGE_HEADER_VER;
    h.version = version;
    h.size = app_size;
    h.load_addr = slot_base(slot);
    memcpy(buf, &h, sizeof h);
    fx_reseal(buf);
}

/* Writes an image buffer (header + app) to a slot the way the bootloader
 * lays it out: header at the slot base, application at IMAGE_APP_OFFSET. */
static inline void fx_install_raw(int slot, const uint8_t *buf, uint32_t len)
{
    hal_flash_erase(slot_base(slot), SLOT_SIZE);
    hal_flash_write(slot_base(slot), buf, IMAGE_HEADER_SIZE);
    hal_flash_write(slot_base(slot) + IMAGE_APP_OFFSET, buf + IMAGE_HEADER_SIZE,
                    len - IMAGE_HEADER_SIZE);
}

static inline void fx_install_image(int slot, uint32_t app_size, uint32_t version)
{
    fx_make_image(fx_buf, app_size, version, slot);
    fx_install_raw(slot, fx_buf, IMAGE_HEADER_SIZE + app_size);
}

#endif
