#include <stddef.h>
#include "core/meta.h"
#include "core/crc.h"
#include "core/image.h"
#include "hal/hal.h"

static const uint32_t copy_addr[2] = { META0_ADDR, META1_ADDR };

static bool read_copy(int i, meta_t *m)
{
    hal_flash_read(copy_addr[i], m, sizeof *m);
    if (m->magic != META_MAGIC)
        return false;
    if (crc32_update(0, m, offsetof(meta_t, crc)) != m->crc)
        return false;
    /* A record with a good checksum but impossible values was written by
     * something else; do not act on it. */
    for (int s = 0; s < SLOT_COUNT; s++) {
        if (m->slot_state[s] > SLOT_BAD)
            return false;
    }
    return m->active_slot < SLOT_COUNT && m->trial_attempts_left <= META_TRIAL_ATTEMPTS;
}

/* Returns the index of the newest valid copy, or -1. */
static int newest_copy(meta_t *m)
{
    meta_t c[2];
    bool ok0 = read_copy(0, &c[0]);
    bool ok1 = read_copy(1, &c[1]);
    int best;

    if (ok0 && ok1)
        best = c[1].seq > c[0].seq ? 1 : 0;
    else if (ok0)
        best = 0;
    else if (ok1)
        best = 1;
    else
        return -1;
    *m = c[best];
    return best;
}

bool meta_load(meta_t *m)
{
    return newest_copy(m) >= 0;
}

status_t meta_store(meta_t *m)
{
    meta_t cur;
    int newest = newest_copy(&cur);
    int target = newest == 0 ? 1 : 0;   /* never touch the newest valid copy */

    if (newest >= 0 && cur.seq > m->seq)
        m->seq = cur.seq;
    m->seq++;
    m->magic = META_MAGIC;
    m->crc = crc32_update(0, m, offsetof(meta_t, crc));

    if (hal_flash_erase(copy_addr[target], FLASH_SECTOR_SIZE) < 0)
        return ST_FLASH_ERASE_FAILED;
    if (hal_flash_write(copy_addr[target], m, sizeof *m) < 0)
        return ST_FLASH_WRITE_FAILED;
    return ST_OK;
}

void meta_rebuild(meta_t *m)
{
    uint32_t best_version = 0;

    m->magic = META_MAGIC;
    m->seq = 0;
    m->trial_attempts_left = 0;
    m->active_slot = 0;
    m->last_boot_status = ST_OK;
    m->crc = 0;

    for (int s = 0; s < SLOT_COUNT; s++) {
        image_header_t h;
        if (image_validate_slot(s, &h) == ST_OK) {
            m->slot_state[s] = SLOT_CONFIRMED;
            if (h.version >= best_version) {
                best_version = h.version;
                m->active_slot = (uint8_t)s;
            }
        } else {
            m->slot_state[s] = SLOT_EMPTY;
        }
    }
}
