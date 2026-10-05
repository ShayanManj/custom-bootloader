/* Firmware image format: a 64-byte header followed by the application
 * binary, whose vector table starts right after the header. */
#ifndef IMAGE_H
#define IMAGE_H

#include <stdint.h>
#include "core/status.h"

#define IMAGE_MAGIC       0x424F4F54u   /* "BOOT" */
#define IMAGE_HEADER_SIZE 64u
#define IMAGE_HEADER_VER  1u
#define IMAGE_MIN_SIZE    8u            /* initial SP + reset vector */

#define IMAGE_VERSION(maj, min, pat) \
    (((uint32_t)(maj) << 24) | ((uint32_t)(min) << 16) | (uint32_t)(pat))

typedef struct {
    uint32_t magic;
    uint16_t header_version;
    uint16_t flags;          /* reserved, 0 */
    uint32_t version;        /* IMAGE_VERSION(major, minor, patch) */
    uint32_t size;           /* application bytes, header excluded */
    uint32_t load_addr;      /* base address of the slot the image is linked for */
    uint32_t image_crc;      /* CRC-32 of the application bytes */
    uint8_t  reserved[36];
    uint32_t header_crc;     /* CRC-32 of the 60 bytes above */
} image_header_t;

_Static_assert(sizeof(image_header_t) == IMAGE_HEADER_SIZE, "image header must be 64 bytes");

/* Checks everything that can be checked from the header alone, for an
 * image that is (or will be) stored in the given slot. */
status_t image_check_header(const image_header_t *h, int slot);

/* Full validation of the image stored in a slot: header, image CRC, and
 * vector table sanity. On ST_OK the header is copied to *out if not NULL. */
status_t image_validate_slot(int slot, image_header_t *out);

#endif
