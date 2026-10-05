/* Boot metadata: the state of each slot and of the last boot. The record
 * is stored twice, one flash sector each, so that a power cut during a
 * write always leaves one intact copy. */
#ifndef META_H
#define META_H

#include <stdbool.h>
#include <stdint.h>
#include "core/layout.h"
#include "core/status.h"

typedef enum {
    SLOT_EMPTY = 0,     /* nothing usable in the slot */
    SLOT_NEW,           /* freshly written image, never booted */
    SLOT_TRIAL,         /* booted but not yet confirmed by the application */
    SLOT_CONFIRMED,     /* known-good image */
    SLOT_BAD,           /* failed validation or ran out of trial attempts */
} slot_state_t;

#define META_MAGIC          0x4D455441u   /* "META" */
#define META_TRIAL_ATTEMPTS 3

typedef struct {
    uint32_t magic;
    uint32_t seq;                       /* higher value = newer copy */
    uint8_t  slot_state[SLOT_COUNT];
    uint8_t  trial_attempts_left;
    uint8_t  active_slot;               /* slot chosen by the last boot decision */
    uint32_t last_boot_status;
    uint32_t crc;                       /* CRC-32 of the fields above */
} meta_t;

/* Loads the newest valid copy. Returns false if neither copy is valid. */
bool meta_load(meta_t *m);

/* Writes *m as the newest record, replacing the older (or invalid) copy.
 * Updates m->magic, m->seq and m->crc. */
status_t meta_store(meta_t *m);

/* Builds a record from the slot contents alone, for when no valid copy
 * exists: a slot holding a valid image is CONFIRMED, anything else EMPTY.
 * Does not write to flash. */
void meta_rebuild(meta_t *m);

#endif
