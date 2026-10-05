/* Firmware update session: handles protocol requests and writes the new
 * image to the inactive slot. */
#ifndef UPDATE_H
#define UPDATE_H

#include <stdbool.h>
#include "core/image.h"
#include "core/meta.h"
#include "core/proto.h"

#define UPDATE_START_FORCE  0x01u   /* START option: allow same or older version */
#define UPDATE_DATA_MAX     (PROTO_MAX_PAYLOAD - 4u)

typedef struct {
    meta_t        *meta;
    const uint8_t *bl_version;   /* major, minor, patch */
    bool           active;       /* a transfer is in progress */
    int            slot;
    image_header_t hdr;
    uint32_t       next_offset;
    uint32_t       last_len;     /* length of the last accepted DATA chunk */
} update_t;

void update_init(update_t *u, meta_t *m, const uint8_t bl_version[3]);

/* Handles one request and fills in the response (always exactly one).
 * Metadata changes are stored to flash before the response is returned.
 * Returns true when the host asked to leave update mode (BOOT). */
bool update_handle(update_t *u, const frame_t *req, frame_t *rsp);

#endif
