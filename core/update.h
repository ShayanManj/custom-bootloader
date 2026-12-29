/* Firmware update session: handles protocol requests and writes the new
 * image to the inactive slot. */
#ifndef UPDATE_H
#define UPDATE_H

#include <stdbool.h>
#include "core/image.h"
#include "core/meta.h"
#include "core/proto.h"

/* START carries the image header, its signature, and optionally one byte
 * of options. */
#define UPDATE_START_SIZE   (IMAGE_HEADER_SIZE + IMAGE_SIG_SIZE)
#define UPDATE_START_FORCE  0x01u   /* START option: allow same or older version */
#define UPDATE_DATA_MAX     (PROTO_MAX_PAYLOAD - 4u)

typedef struct {
    meta_t        *meta;
    const uint8_t *bl_version;   /* major, minor, patch */
    bool           active;       /* a transfer is in progress */
    bool           finished;     /* the last transfer was installed by END */
    int            slot;
    image_header_t hdr;
    uint8_t        sig[IMAGE_SIG_SIZE];
    uint32_t       next_offset;
    uint32_t       last_len;     /* length of the last accepted DATA chunk */
} update_t;

void update_init(update_t *u, meta_t *m, const uint8_t bl_version[3]);

/* Handles one request and fills in the response (always exactly one).
 * Metadata changes are stored to flash before the response is returned.
 * Returns true when the host asked to leave update mode (BOOT). */
bool update_handle(update_t *u, const frame_t *req, frame_t *rsp);

/* Runs update mode on the UART: reads request frames, answers each one,
 * and feeds the watchdog. Returns when the host sends BOOT, or when no
 * valid frame has arrived for idle_ms. Once a host has sent a valid frame
 * the limit becomes UPDATE_IDLE_MS. In recovery mode there is nothing to
 * fall back to, so only BOOT ends it. */
#define UPDATE_IDLE_MS 10000u
void update_serve(meta_t *m, const uint8_t bl_version[3], uint32_t idle_ms, bool recovery);

#endif
