/* Slot selection: which image to boot, and which slot an update goes to. */
#ifndef SLOT_H
#define SLOT_H

#include <stdbool.h>
#include "core/image.h"
#include "core/meta.h"

typedef struct {
    int            slot;
    status_t       status;   /* ST_OK, ST_OK_TRIAL, ST_ROLLED_BACK or ST_NO_VALID_IMAGE */
    image_header_t hdr;
} boot_choice_t;

/* Decides which slot to boot and updates *m accordingly:
 *   - a slot whose image fails validation becomes BAD
 *   - a NEW slot becomes TRIAL with a full set of attempts
 *   - booting a TRIAL slot consumes one attempt; with none left it becomes
 *     BAD and the decision falls back to a CONFIRMED slot (ST_ROLLED_BACK)
 * A pending update (NEW or TRIAL) is preferred over CONFIRMED images; among
 * CONFIRMED images the active slot is preferred, then the highest version.
 * Returns false with ST_NO_VALID_IMAGE if nothing can be booted.
 * *dirty is set when *m was changed; the caller stores it. */
bool slot_select(meta_t *m, boot_choice_t *c, bool *dirty);

/* Fully validates every CONFIRMED image and marks the ones that fail BAD,
 * so that decisions made before the next boot selection (which slot an
 * update may overwrite) rest on images known to be intact. */
void slot_check_confirmed(meta_t *m, bool *dirty);

/* The slot the next update is written to: never the confirmed image in use. */
int slot_update_target(const meta_t *m);

/* Version of the confirmed image in use (the active slot, or failing that
 * the newest CONFIRMED one). Returns false if no slot is CONFIRMED. */
bool slot_confirmed_version(const meta_t *m, uint32_t *version);

/* Version of the image in a slot, from its header; 0 if the header is invalid. */
uint32_t slot_version(int slot);

/* Marks the active slot CONFIRMED if it is on trial. */
void slot_confirm_active(meta_t *m, bool *dirty);

#endif
