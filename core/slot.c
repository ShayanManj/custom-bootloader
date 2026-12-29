#include <stddef.h>
#include "core/slot.h"
#include "hal/hal.h"

static bool is_pending(uint8_t state)
{
    return state == SLOT_NEW || state == SLOT_TRIAL;
}

/* Makes the image in a slot fail validation by clearing its magic number
 * (a write that only clears bits, so no erase is needed). A rejected image
 * must not look valid to anyone who later judges the slot by its contents
 * alone, as meta_rebuild() does. */
static void invalidate(int slot)
{
    const uint32_t zero = 0;

    hal_flash_write(slot_base(slot), &zero, sizeof zero);
}

uint32_t slot_version(int slot)
{
    image_header_t h;

    hal_flash_read(slot_base(slot), &h, sizeof h);
    return image_check_header(&h, slot) == ST_OK ? h.version : 0;
}

/* The known-good image in use: the active slot if it is CONFIRMED,
 * otherwise the CONFIRMED slot with the highest version. Returns -1 if no
 * slot is CONFIRMED.
 *
 * The active slot comes first so that a deliberately installed older
 * version stays in use instead of losing to a newer image left in the
 * other slot. */
static int best_confirmed(const meta_t *m)
{
    int best = -1;
    uint32_t best_version = 0;

    if (m->slot_state[m->active_slot] == SLOT_CONFIRMED)
        return m->active_slot;

    for (int s = 0; s < SLOT_COUNT; s++) {
        uint32_t v;
        if (m->slot_state[s] != SLOT_CONFIRMED)
            continue;
        v = slot_version(s);
        if (best < 0 || v > best_version) {
            best = s;
            best_version = v;
        }
    }
    return best;
}

bool slot_select(meta_t *m, boot_choice_t *c, bool *dirty)
{
    bool rolled_back = false;

    for (;;) {
        image_header_t hdr[SLOT_COUNT];
        bool usable[SLOT_COUNT];
        int pick = -1;

        for (int s = 0; s < SLOT_COUNT; s++) {
            usable[s] = false;
            if (m->slot_state[s] != SLOT_CONFIRMED && !is_pending(m->slot_state[s]))
                continue;
            if (image_validate_slot(s, &hdr[s]) == ST_OK) {
                usable[s] = true;
            } else {
                m->slot_state[s] = SLOT_BAD;
                *dirty = true;
            }
        }

        /* A pending update takes priority over confirmed images. */
        for (int s = 0; s < SLOT_COUNT; s++) {
            if (usable[s] && is_pending(m->slot_state[s]) &&
                (pick < 0 || hdr[s].version > hdr[pick].version))
                pick = s;
        }
        if (pick >= 0) {
            if (m->slot_state[pick] == SLOT_NEW) {
                m->slot_state[pick] = SLOT_TRIAL;
                m->trial_attempts_left = META_TRIAL_ATTEMPTS;
            }
            *dirty = true;
            if (m->trial_attempts_left == 0) {
                /* It was started the allowed number of times and never
                 * confirmed itself: give up on it. */
                m->slot_state[pick] = SLOT_BAD;
                invalidate(pick);
                rolled_back = true;
                continue;
            }
            m->trial_attempts_left--;
            c->slot = pick;
            c->status = ST_OK_TRIAL;
            c->hdr = hdr[pick];
            return true;
        }

        /* Slots that failed validation were marked BAD above, so this is
         * the active image if it is still good, else the newest good one. */
        pick = best_confirmed(m);
        if (pick < 0) {
            c->slot = -1;
            c->status = ST_NO_VALID_IMAGE;
            return false;
        }
        c->slot = pick;
        c->status = rolled_back ? ST_ROLLED_BACK : ST_OK;
        c->hdr = hdr[pick];
        return true;
    }
}

void slot_check_confirmed(meta_t *m, bool *dirty)
{
    for (int s = 0; s < SLOT_COUNT; s++) {
        if (m->slot_state[s] == SLOT_CONFIRMED && image_validate_slot(s, NULL) != ST_OK) {
            m->slot_state[s] = SLOT_BAD;
            *dirty = true;
        }
    }
}

int slot_update_target(const meta_t *m)
{
    int best = best_confirmed(m);

    if (best >= 0)
        return 1 - best;
    /* No known-good image: avoid overwriting one that is being tried. */
    return is_pending(m->slot_state[0]) ? 1 : 0;
}

bool slot_confirmed_version(const meta_t *m, uint32_t *version)
{
    int best = best_confirmed(m);

    if (best < 0)
        return false;
    *version = slot_version(best);
    return true;
}

void slot_confirm_active(meta_t *m, bool *dirty)
{
    if (m->slot_state[m->active_slot] == SLOT_TRIAL) {
        m->slot_state[m->active_slot] = SLOT_CONFIRMED;
        m->trial_attempts_left = 0;
        *dirty = true;
    }
}
