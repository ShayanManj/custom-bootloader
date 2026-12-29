#include <stdbool.h>
#include "core/image.h"
#include "core/crc.h"
#include "core/layout.h"
#include "core/sha256.h"
#include "hal/hal.h"
#include "uECC.h"

status_t image_check_header(const image_header_t *h, int slot)
{
    if (h->magic != IMAGE_MAGIC || h->header_version != IMAGE_HEADER_VER)
        return ST_BAD_MAGIC;
    if (crc32_update(0, h, IMAGE_HEADER_SIZE - 4u) != h->header_crc)
        return ST_BAD_HEADER_CRC;
    if (h->size < IMAGE_MIN_SIZE || h->size > IMAGE_MAX_SIZE)
        return ST_BAD_SIZE;
    if (h->load_addr != slot_base(slot))
        return ST_BAD_LOAD_ADDR;
    return ST_OK;
}

status_t image_check_signature(const image_header_t *h, const uint8_t sig[IMAGE_SIG_SIZE])
{
    uint8_t digest[SHA256_SIZE];

    hal_wdt_feed();                         /* verification takes a while and cannot feed it */
    sha256(h, IMAGE_HEADER_SIZE, digest);
    /* uECC_verify also rejects a public key that is not on the curve and
     * signature values outside 1..n-1, which is what erased flash holds. */
    if (uECC_verify(image_pubkey, digest, sizeof digest, sig, uECC_secp256r1()) != 1)
        return ST_BAD_SIGNATURE;
    return ST_OK;
}

static bool same(const uint8_t *a, const uint8_t *b, uint32_t n)
{
    uint8_t diff = 0;

    while (n--)
        diff |= (uint8_t)(*a++ ^ *b++);
    return diff == 0;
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
    uint8_t sig[IMAGE_SIG_SIZE];
    uint8_t hash[IMAGE_HASH_SIZE];
    uint32_t base = slot_base(slot);
    status_t st;

    hal_flash_read(base, &h, sizeof h);
    st = image_check_header(&h, slot);
    if (st != ST_OK)
        return st;
    /* Nothing in the header is trusted until its signature has been
     * checked; after that, its hash decides whether the body is genuine. */
    hal_flash_read(base + IMAGE_SIG_OFFSET, sig, sizeof sig);
    st = image_check_signature(&h, sig);
    if (st != ST_OK)
        return st;
    /* The CRC is redundant once the hash matches. It stays because it tells
     * accidental damage (BAD_IMAGE_CRC) apart from a body altered so that
     * its CRC still matches (BAD_IMAGE_HASH). */
    if (crc32_flash(base + IMAGE_APP_OFFSET, h.size) != h.image_crc)
        return ST_BAD_IMAGE_CRC;
    sha256_flash(base + IMAGE_APP_OFFSET, h.size, hash);
    if (!same(hash, h.image_hash, sizeof hash))
        return ST_BAD_IMAGE_HASH;
    st = check_vectors(base + IMAGE_APP_OFFSET, h.size);
    if (st != ST_OK)
        return st;
    if (out)
        *out = h;
    return ST_OK;
}
