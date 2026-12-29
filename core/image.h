/* Firmware image format.
 *
 * An image file is a 64-byte header, the application binary, and a 64-byte
 * signature. In a slot, the header sits at the slot base, the signature
 * right after it, and the application at IMAGE_APP_OFFSET.
 *
 * The header carries the SHA-256 of the application, and the signature is
 * ECDSA P-256 over the SHA-256 of the header. Checking the signature
 * therefore needs only the header, so an update can be refused before
 * anything is erased, and it covers the version and the slot address as
 * well as the application.
 *
 * The application begins with its vector table, and the
 * CPU ignores the low bits of the vector table address (VTOR), so the
 * table has to start on a boundary at least as large as the table: 512
 * bytes covers tables of up to 128 entries. */
#ifndef IMAGE_H
#define IMAGE_H

#include <stdint.h>
#include "core/layout.h"
#include "core/status.h"

#define IMAGE_MAGIC       0x424F4F54u   /* "BOOT" */
#define IMAGE_HEADER_SIZE 64u
#define IMAGE_HEADER_VER  2u
#define IMAGE_HASH_SIZE   32u           /* SHA-256 */
#define IMAGE_SIG_SIZE    64u           /* ECDSA P-256: r, s, big-endian */
#define IMAGE_SIG_OFFSET  IMAGE_HEADER_SIZE
#define IMAGE_PUBKEY_SIZE 64u           /* P-256 point: X, Y, big-endian */
#define IMAGE_APP_OFFSET  0x200u
#define IMAGE_MAX_SIZE    (SLOT_SIZE - IMAGE_APP_OFFSET)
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
    uint8_t  image_hash[IMAGE_HASH_SIZE];   /* SHA-256 of the application bytes */
    uint8_t  reserved[4];
    uint32_t header_crc;     /* CRC-32 of the 60 bytes above */
} image_header_t;

_Static_assert(sizeof(image_header_t) == IMAGE_HEADER_SIZE, "image header must be 64 bytes");

/* The key that firmware must be signed with. Its private half never
 * reaches the device. Generated into the build from the signing key by
 * `fwtool.py pubkey` (see the Makefile). */
extern const uint8_t image_pubkey[IMAGE_PUBKEY_SIZE];

/* Checks everything that can be checked from the header alone, for an
 * image that is (or will be) stored in the given slot. */
status_t image_check_header(const image_header_t *h, int slot);

/* Checks that sig is a signature of the header made with the private half
 * of image_pubkey. Returns ST_OK or ST_BAD_SIGNATURE. */
status_t image_check_signature(const image_header_t *h, const uint8_t sig[IMAGE_SIG_SIZE]);

/* Full validation of the image stored in a slot: header, signature, image
 * CRC and hash, and vector table sanity. On ST_OK the header is copied to
 * *out if not NULL. */
status_t image_validate_slot(int slot, image_header_t *out);

#endif
