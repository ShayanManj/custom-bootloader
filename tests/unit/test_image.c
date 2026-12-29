#include <stddef.h>
#include "test.h"
#include "fixtures.h"
#include "hal/host/hal_host.h"

#define APP_SIZE 1000u
#define VER      IMAGE_VERSION(1, 2, 3)
#define HDR(field) offsetof(image_header_t, field)

static void put32(uint32_t off, uint32_t v)
{
    memcpy(fx_buf + off, &v, 4);
}

/* Starts every test from a valid slot-A image in fx_buf and blank flash. */
static void fresh(void)
{
    host_flash_reset(0xFF);
    fx_make_image(fx_buf, APP_SIZE, VER, 0);
}

static status_t validate_in(int slot)
{
    fx_install_raw(slot, fx_buf, IMAGE_HEADER_SIZE + APP_SIZE);
    return image_validate_slot(slot, NULL);
}

TEST(valid_image_is_accepted_and_header_returned)
{
    image_header_t h;
    fresh();
    fx_install_raw(0, fx_buf, IMAGE_HEADER_SIZE + APP_SIZE);
    CHECK_EQ(image_validate_slot(0, &h), ST_OK);
    CHECK_EQ(h.version, VER);
    CHECK_EQ(h.size, APP_SIZE);
}

TEST(wrong_magic_is_rejected)
{
    fresh();
    fx_buf[0] ^= 0x01;
    CHECK_EQ(validate_in(0), ST_BAD_MAGIC);
}

TEST(unknown_header_version_is_rejected)
{
    fresh();
    fx_buf[HDR(header_version)] = IMAGE_HEADER_VER + 1;
    fx_reseal(fx_buf);
    CHECK_EQ(validate_in(0), ST_BAD_MAGIC);
}

TEST(header_corruption_is_detected)
{
    fresh();
    fx_buf[HDR(version)] ^= 0x80;
    CHECK_EQ(validate_in(0), ST_BAD_HEADER_CRC);
    fresh();
    fx_buf[HDR(image_hash) + 10] ^= 0x01;
    CHECK_EQ(validate_in(0), ST_BAD_HEADER_CRC);
}

TEST(impossible_sizes_are_rejected)
{
    static const uint32_t bad[] = { 0, 4, SLOT_SIZE - IMAGE_APP_OFFSET + 1, SLOT_SIZE, 0xFFFFFFFFu };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        fresh();
        put32(HDR(size), bad[i]);
        fx_reseal(fx_buf);
        CHECK_EQ(validate_in(0), ST_BAD_SIZE);
    }
}

TEST(image_filling_the_whole_slot_is_accepted)
{
    host_flash_reset(0xFF);
    fx_install_image(0, SLOT_SIZE - IMAGE_APP_OFFSET, VER);
    CHECK_EQ(image_validate_slot(0, NULL), ST_OK);
}

TEST(image_linked_for_other_slot_is_rejected)
{
    fresh();
    CHECK_EQ(validate_in(1), ST_BAD_LOAD_ADDR);
}

TEST(body_corruption_is_detected)
{
    fresh();
    fx_buf[IMAGE_HEADER_SIZE + 500] ^= 0x01;
    CHECK_EQ(validate_in(0), ST_BAD_IMAGE_CRC);
}

/* --- authenticity: the checks above catch accidents, these catch intent --- */

TEST(signature_from_another_key_is_rejected)
{
    fresh();
    fx_sign_with(fx_buf, fx_other_private_key);
    CHECK_EQ(validate_in(0), ST_BAD_SIGNATURE);
}

TEST(damaged_signature_is_rejected)
{
    for (unsigned i = 0; i < IMAGE_SIG_SIZE; i += 9) {
        fresh();
        fx_sig(fx_buf)[i] ^= 0x10;
        CHECK_EQ(validate_in(0), ST_BAD_SIGNATURE);
    }
}

TEST(missing_signature_is_rejected)
{
    fresh();
    memset(fx_sig(fx_buf), 0xFF, IMAGE_SIG_SIZE);       /* erased flash */
    CHECK_EQ(validate_in(0), ST_BAD_SIGNATURE);
    fresh();
    memset(fx_sig(fx_buf), 0x00, IMAGE_SIG_SIZE);
    CHECK_EQ(validate_in(0), ST_BAD_SIGNATURE);
}

/* Someone without the key changes a header field and repairs the CRC, the
 * way a CRC-only bootloader could be fooled. */
TEST(header_changed_after_signing_is_rejected)
{
    image_header_t h;

    fresh();
    memcpy(&h, fx_buf, sizeof h);
    h.version = IMAGE_VERSION(9, 0, 0);                 /* pass an old image off as new */
    h.header_crc = crc32_update(0, &h, IMAGE_HEADER_SIZE - 4);
    memcpy(fx_buf, &h, sizeof h);
    CHECK_EQ(validate_in(0), ST_BAD_SIGNATURE);
}

/* The same for the application: new code, CRC and hash repaired, but the
 * signature cannot be. */
TEST(body_changed_and_checksums_repaired_is_rejected)
{
    image_header_t h;

    fresh();
    fx_buf[IMAGE_HEADER_SIZE + 500] ^= 0x01;
    memcpy(&h, fx_buf, sizeof h);
    h.image_crc = crc32_update(0, fx_buf + IMAGE_HEADER_SIZE, h.size);
    sha256(fx_buf + IMAGE_HEADER_SIZE, h.size, h.image_hash);
    h.header_crc = crc32_update(0, &h, IMAGE_HEADER_SIZE - 4);
    memcpy(fx_buf, &h, sizeof h);
    CHECK_EQ(validate_in(0), ST_BAD_SIGNATURE);
}

/* A genuine header and signature moved onto a different application. A
 * CRC-32 is easy to match on purpose, so the header's SHA-256 is what ties
 * the application to the signature. Here the CRC is made to match by
 * signing a header that carries the wrong hash. */
TEST(body_that_does_not_match_the_signed_hash_is_rejected)
{
    fresh();
    fx_buf[HDR(image_hash) + 3] ^= 0x40;
    fx_resign(fx_buf);
    CHECK_EQ(validate_in(0), ST_BAD_IMAGE_HASH);
}

TEST(signature_is_bound_to_the_slot)
{
    /* A slot-A image stays signed when copied to slot B, but its load
     * address is part of what was signed and still says slot A. */
    fresh();
    CHECK_EQ(validate_in(1), ST_BAD_LOAD_ADDR);
}

TEST(test_key_pair_is_consistent)
{
    uint8_t pub[IMAGE_PUBKEY_SIZE];
    CHECK_EQ(uECC_compute_public_key(fx_private_key, pub, uECC_secp256r1()), 1);
    CHECK(memcmp(pub, image_pubkey, sizeof pub) == 0);
}

TEST(stack_pointer_outside_ram_is_rejected)
{
    static const uint32_t bad[] = { 0, RAM_BASE, RAM_BASE + RAM_SIZE + 4, RAM_BASE + 0x1001 };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        fresh();
        put32(IMAGE_HEADER_SIZE, bad[i]);
        fx_reseal(fx_buf);
        CHECK_EQ(validate_in(0), ST_BAD_VECTORS);
    }
}

TEST(reset_vector_outside_image_is_rejected)
{
    static const uint32_t bad[] = {
        SLOT_A_BASE + IMAGE_APP_OFFSET + 8,                     /* not Thumb */
        (SLOT_A_BASE + IMAGE_APP_OFFSET + APP_SIZE) | 1,        /* one past the end */
        (SLOT_A_BASE + 8) | 1,                                  /* inside the header */
        (SLOT_B_BASE + IMAGE_APP_OFFSET + 8) | 1,               /* other slot */
        0xFFFFFFFFu,
    };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        fresh();
        put32(IMAGE_HEADER_SIZE + 4, bad[i]);
        fx_reseal(fx_buf);
        CHECK_EQ(validate_in(0), ST_BAD_VECTORS);
    }
}

/* The CPU ignores the low bits of the vector table address, so the table
 * must sit on a boundary at least as large as the table itself. */
TEST(application_starts_on_a_vector_table_boundary)
{
    CHECK_EQ(IMAGE_APP_OFFSET % 512u, 0);
    CHECK(IMAGE_APP_OFFSET >= IMAGE_HEADER_SIZE);
    fresh();
    fx_install_raw(0, fx_buf, IMAGE_HEADER_SIZE + APP_SIZE);
    CHECK_EQ(*host_flash_ptr(SLOT_A_BASE + IMAGE_APP_OFFSET), fx_buf[IMAGE_HEADER_SIZE]);
    CHECK_EQ(image_validate_slot(0, NULL), ST_OK);
}

/* Checksumming a full slot takes long enough on real hardware to matter
 * to a running watchdog. */
TEST(validating_a_large_image_feeds_the_watchdog)
{
    int feeds;
    host_flash_reset(0xFF);
    fx_install_image(0, 100000, VER);
    feeds = host_wdt_feeds();
    CHECK_EQ(image_validate_slot(0, NULL), ST_OK);
    CHECK(host_wdt_feeds() - feeds >= 100);
}

TEST(blank_slot_is_rejected)
{
    host_flash_reset(0xFF);
    CHECK_EQ(image_validate_slot(0, NULL), ST_BAD_MAGIC);
    host_flash_reset(0x00);
    CHECK_EQ(image_validate_slot(1, NULL), ST_BAD_MAGIC);
}

TEST_MAIN()
