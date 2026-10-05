#include "core/image.h"
#include "core/crc.h"
#include "core/layout.h"
#include "hal/hal.h"

status_t image_check_header(const image_header_t *h, int slot)
{
    if (h->magic != IMAGE_MAGIC || h->header_version != IMAGE_HEADER_VER)
        return ST_BAD_MAGIC;
    if (crc32_update(0, h, IMAGE_HEADER_SIZE - 4u) != h->header_crc)
        return ST_BAD_HEADER_CRC;
    if (h->size < IMAGE_MIN_SIZE || h->size > SLOT_SIZE - IMAGE_HEADER_SIZE)
        return ST_BAD_SIZE;
    if (h->load_addr != slot_base(slot))
        return ST_BAD_LOAD_ADDR;
    return ST_OK;
}

/* The first two vector table entries are what the bootloader loads into SP
 * and PC. An image whose entries point nowhere sensible must not be started
 * even if its checksum is correct. */
static status_t check_vectors(uint32_t app_base, uint32_t size)
{
    uint32_t vec[2];
    uint32_t sp, pc;

    hal_flash_read(app_base, vec, sizeof vec);
    sp = vec[0];
    pc = vec[1];

    if (sp <= RAM_BASE || sp > RAM_BASE + RAM_SIZE || (sp & 3u))
        return ST_BAD_VECTORS;
    if (!(pc & 1u))                         /* Cortex-M runs Thumb code only */
        return ST_BAD_VECTORS;
    pc &= ~1u;
    if (pc < app_base || pc - app_base >= size)
        return ST_BAD_VECTORS;
    return ST_OK;
}

status_t image_validate_slot(int slot, image_header_t *out)
{
    image_header_t h;
    uint32_t base = slot_base(slot);
    status_t st;

    hal_flash_read(base, &h, sizeof h);
    st = image_check_header(&h, slot);
    if (st != ST_OK)
        return st;
    if (crc32_flash(base + IMAGE_HEADER_SIZE, h.size) != h.image_crc)
        return ST_BAD_IMAGE_CRC;
    st = check_vectors(base + IMAGE_HEADER_SIZE, h.size);
    if (st != ST_OK)
        return st;
    if (out)
        *out = h;
    return ST_OK;
}
