/* Test images. In a buffer an image is laid out as in an image file:
 * header, application, signature. */
#ifndef FIXTURES_H
#define FIXTURES_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/crc.h"
#include "core/image.h"
#include "core/layout.h"
#include "core/sha256.h"
#include "core/update.h"
#include "fixtures_key.h"
#include "hal/hal.h"
#include "uECC.h"

static uint8_t fx_buf[SLOT_SIZE];

/* Where the signature of the image in a buffer sits. An impossible size in
 * the header (some tests want one) is treated as an empty application. */
static inline uint8_t *fx_sig(uint8_t *buf)
{
    image_header_t h;
    memcpy(&h, buf, sizeof h);
    return buf + IMAGE_HEADER_SIZE + (h.size <= IMAGE_MAX_SIZE ? h.size : 0);
}

/* Signs the header as it stands, with the given private key. */
static inline void fx_sign_with(uint8_t *buf, const uint8_t *private_key)
{
    uint8_t digest[SHA256_SIZE];
    int ok;

    sha256(buf, IMAGE_HEADER_SIZE, digest);
    ok = uECC_sign(private_key, digest, sizeof digest, fx_sig(buf), uECC_secp256r1());
    if (!ok) {
        printf("fixtures: signing failed\n");
        abort();
    }
}

/* Recomputes the header CRC and signs again, leaving the image CRC and hash
 * alone: for tests that want a properly signed header whose claims about
 * the application are wrong. */
static inline void fx_resign(uint8_t *buf)
{
    image_header_t h;
    memcpy(&h, buf, sizeof h);
    h.header_crc = crc32_update(0, &h, IMAGE_HEADER_SIZE - 4);
    memcpy(buf, &h, sizeof h);
    fx_sign_with(buf, fx_private_key);
}

/* Makes the image in a buffer valid again after a change to its header or
 * application: recomputes the CRCs and the hash, and signs it. */
static inline void fx_reseal(uint8_t *buf)
{
    image_header_t h;
    memcpy(&h, buf, sizeof h);
    if (h.size <= IMAGE_MAX_SIZE) {
        h.image_crc = crc32_update(0, buf + IMAGE_HEADER_SIZE, h.size);
        sha256(buf + IMAGE_HEADER_SIZE, h.size, h.image_hash);
    }
    memcpy(buf, &h, sizeof h);
    fx_resign(buf);
}

/* Builds a valid image for the given slot. The buffer must hold
 * IMAGE_HEADER_SIZE + app_size + IMAGE_SIG_SIZE bytes. */
static inline void fx_make_image(uint8_t *buf, uint32_t app_size, uint32_t version, int slot)
{
    image_header_t h;
    uint32_t sp = RAM_BASE + RAM_SIZE - 0x100u;
    uint32_t pc = (slot_base(slot) + IMAGE_APP_OFFSET + 8u) | 1u;
    uint8_t *app = buf + IMAGE_HEADER_SIZE;

    for (uint32_t i = 0; i < app_size; i++)
        app[i] = (uint8_t)(i * 31u + version);
    memcpy(app, &sp, 4);
    memcpy(app + 4, &pc, 4);

    memset(&h, 0, sizeof h);
    h.magic = IMAGE_MAGIC;
    h.header_version = IMAGE_HEADER_VER;
    h.version = version;
    h.size = app_size;
    h.load_addr = slot_base(slot);
    memcpy(buf, &h, sizeof h);
    fx_reseal(buf);
}

/* Writes an image buffer to a slot the way the bootloader lays it out:
 * header at the slot base, signature after it, application at
 * IMAGE_APP_OFFSET. len counts the header and the application. */
static inline void fx_install_raw(int slot, const uint8_t *buf, uint32_t len)
{
    hal_flash_erase(slot_base(slot), SLOT_SIZE);
    hal_flash_write(slot_base(slot), buf, IMAGE_HEADER_SIZE);
    hal_flash_write(slot_base(slot) + IMAGE_SIG_OFFSET, buf + len, IMAGE_SIG_SIZE);
    hal_flash_write(slot_base(slot) + IMAGE_APP_OFFSET, buf + IMAGE_HEADER_SIZE,
                    len - IMAGE_HEADER_SIZE);
}

/* Builds the payload of a START request for the image in a buffer. Returns
 * its length, without an options byte. */
static inline uint16_t fx_start_payload(uint8_t *out, uint8_t *buf)
{
    memcpy(out, buf, IMAGE_HEADER_SIZE);
    memcpy(out + IMAGE_HEADER_SIZE, fx_sig(buf), IMAGE_SIG_SIZE);
    return UPDATE_START_SIZE;
}

static inline void fx_install_image(int slot, uint32_t app_size, uint32_t version)
{
    fx_make_image(fx_buf, app_size, version, slot);
    fx_install_raw(slot, fx_buf, IMAGE_HEADER_SIZE + app_size);
}

#endif
