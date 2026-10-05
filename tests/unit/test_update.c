#include <stddef.h>
#include "test.h"
#include "fixtures.h"
#include "core/slot.h"
#include "core/update.h"
#include "hal/host/hal_host.h"

#define V1 IMAGE_VERSION(1, 0, 0)
#define V2 IMAGE_VERSION(1, 1, 0)
#define APP 10000u
#define CHUNK UPDATE_DATA_MAX

static const uint8_t bl_ver[3] = { 1, 0, 0 };
static meta_t m;
static update_t u;
static frame_t rsp;
static bool leave;
static uint8_t seq;
static uint8_t img[IMAGE_HEADER_SIZE + APP];

static void send(uint8_t type, const void *payload, uint16_t len)
{
    frame_t req;
    req.type = type;
    req.seq = ++seq;
    req.len = len;
    if (len)
        memcpy(req.payload, payload, len);
    memset(&rsp, 0xEE, sizeof rsp);
    leave = update_handle(&u, &req, &rsp);
}

static uint32_t rsp32(void)
{
    uint32_t v;
    memcpy(&v, rsp.payload, 4);
    return v;
}

#define CHECK_ACK() \
    do { CHECK_EQ(rsp.type, PT_ACK); CHECK_EQ(rsp.seq, seq); } while (0)
#define CHECK_NACK(st) \
    do { CHECK_EQ(rsp.type, PT_NACK); CHECK_EQ(rsp.len, 4); CHECK_EQ(rsp32(), st); } while (0)

/* A device with the given confirmed images (version 0 = blank slot). */
static void device(uint32_t ver_a, uint32_t ver_b)
{
    host_flash_reset(0xFF);
    if (ver_a)
        fx_install_image(0, 600, ver_a);
    if (ver_b)
        fx_install_image(1, 600, ver_b);
    meta_rebuild(&m);
    meta_store(&m);
    update_init(&u, &m, bl_ver);
}

static void start(uint8_t options)
{
    uint8_t p[IMAGE_HEADER_SIZE + 1];
    memcpy(p, img, IMAGE_HEADER_SIZE);
    p[IMAGE_HEADER_SIZE] = options;
    send(PT_START, p, sizeof p);
}

static void data(uint32_t offset, uint32_t n)
{
    uint8_t p[PROTO_MAX_PAYLOAD];
    memcpy(p, &offset, 4);
    memcpy(p + 4, img + IMAGE_HEADER_SIZE + offset, n);
    send(PT_DATA, p, (uint16_t)(n + 4));
}

/* Sends all DATA frames for bytes [from, to). */
static void data_range(uint32_t from, uint32_t to)
{
    while (from < to) {
        uint32_t n = to - from < CHUNK ? to - from : CHUNK;
        data(from, n);
        CHECK_ACK();
        from += n;
        CHECK_EQ(rsp32(), from);
    }
}

static slot_state_t stored_state(int slot)
{
    meta_t r;
    CHECK(meta_load(&r));
    return (slot_state_t)r.slot_state[slot];
}

TEST(hello_describes_blank_device)
{
    device(0, 0);
    m.last_boot_status = ST_NO_VALID_IMAGE;
    send(PT_HELLO, NULL, 0);
    CHECK_ACK();
    CHECK_EQ(rsp.len, 20);
    CHECK_EQ(rsp.payload[0], PROTO_VERSION);
    CHECK_EQ(rsp.payload[1], 1);
    CHECK_EQ(rsp.payload[4], SLOT_EMPTY);
    CHECK_EQ(rsp.payload[5], SLOT_EMPTY);
    CHECK_EQ(rsp.payload[6], 0);                    /* update target */
    CHECK_EQ(rsp.payload[16], ST_NO_VALID_IMAGE);
    CHECK(!leave);
}

TEST(hello_reports_versions_and_target)
{
    uint32_t va, vb;
    device(V1, 0);
    send(PT_HELLO, NULL, 0);
    CHECK_EQ(rsp.payload[4], SLOT_CONFIRMED);
    CHECK_EQ(rsp.payload[6], 1);
    CHECK_EQ(rsp.payload[7], 0);                    /* active slot */
    memcpy(&va, rsp.payload + 8, 4);
    memcpy(&vb, rsp.payload + 12, 4);
    CHECK_EQ(va, V1);
    CHECK_EQ(vb, 0);
}

TEST(full_transfer_installs_new_image)
{
    image_header_t h;
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    start(0);
    CHECK_ACK();
    CHECK_EQ(stored_state(1), SLOT_EMPTY);
    data_range(0, APP);
    send(PT_END, NULL, 0);
    CHECK_ACK();
    CHECK_EQ(image_validate_slot(1, &h), ST_OK);
    CHECK_EQ(h.version, V2);
    CHECK(memcmp(host_flash_ptr(SLOT_B_BASE + IMAGE_APP_OFFSET), img + IMAGE_HEADER_SIZE, APP) == 0);
    CHECK_EQ(m.slot_state[1], SLOT_NEW);
    CHECK_EQ(stored_state(1), SLOT_NEW);
    CHECK_EQ(stored_state(0), SLOT_CONFIRMED);
    CHECK_EQ(image_validate_slot(0, NULL), ST_OK);
}

TEST(first_image_can_be_installed_on_blank_device)
{
    device(0, 0);
    fx_make_image(img, APP, V1, 0);
    start(0);
    CHECK_ACK();
    data_range(0, APP);
    send(PT_END, NULL, 0);
    CHECK_ACK();
    CHECK_EQ(stored_state(0), SLOT_NEW);
}

TEST(data_and_end_need_a_started_session)
{
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    data(0, 100);
    CHECK_NACK(ST_NOT_STARTED);
    send(PT_END, NULL, 0);
    CHECK_NACK(ST_NOT_STARTED);
}

TEST(start_rejects_image_for_wrong_slot)
{
    device(V1, 0);
    fx_make_image(img, APP, V2, 0);                 /* target is slot B */
    start(0);
    CHECK_NACK(ST_BAD_LOAD_ADDR);
    CHECK_EQ(image_validate_slot(0, NULL), ST_OK);
}

TEST(start_rejects_bad_headers)
{
    uint32_t big = SLOT_SIZE;
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    img[9] ^= 0x01;
    start(0);
    CHECK_NACK(ST_BAD_HEADER_CRC);

    fx_make_image(img, APP, V2, 1);
    memcpy(img + offsetof(image_header_t, size), &big, 4);
    fx_reseal(img);
    start(0);
    CHECK_NACK(ST_BAD_SIZE);

    send(PT_START, img, 10);                        /* malformed request */
    CHECK_NACK(ST_BAD_SIZE);
    data(0, 10);
    CHECK_NACK(ST_NOT_STARTED);
}

TEST(start_without_options_byte_is_accepted)
{
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    send(PT_START, img, IMAGE_HEADER_SIZE);
    CHECK_ACK();
}

TEST(downgrade_needs_force)
{
    int ops;
    device(V2, 0);
    ops = host_flash_op_count();
    fx_make_image(img, APP, V1, 1);
    start(0);
    CHECK_NACK(ST_VERSION_REJECTED);
    fx_make_image(img, APP, V2, 1);                 /* same version */
    start(0);
    CHECK_NACK(ST_VERSION_REJECTED);
    CHECK_EQ(host_flash_op_count(), ops);           /* nothing was erased */
    start(UPDATE_START_FORCE);
    CHECK_ACK();
}

TEST(repeated_data_frame_is_acked_without_rewriting)
{
    int ops;
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    start(0);
    data(0, CHUNK);
    CHECK_ACK();
    data(CHUNK, 100);
    CHECK_ACK();
    ops = host_flash_op_count();
    data(CHUNK, 100);                               /* host missed the ACK */
    CHECK_ACK();
    CHECK_EQ(rsp32(), CHUNK + 100);
    CHECK_EQ(host_flash_op_count(), ops);
    data_range(CHUNK + 100, APP);
    send(PT_END, NULL, 0);
    CHECK_ACK();
}

TEST(out_of_order_data_is_rejected_but_session_survives)
{
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    start(0);
    data(0, CHUNK);
    data(2 * CHUNK, CHUNK);                         /* gap */
    CHECK_NACK(ST_BAD_OFFSET);
    data(0, 50);                                    /* stale */
    CHECK_NACK(ST_BAD_OFFSET);
    data_range(CHUNK, APP);
    send(PT_END, NULL, 0);
    CHECK_ACK();
}

TEST(data_beyond_announced_size_is_rejected_and_not_written)
{
    static uint8_t small[IMAGE_HEADER_SIZE + 100];
    uint8_t p[4 + 60] = { 0 };
    uint32_t off = 50;
    int ops;
    device(V1, 0);
    fx_make_image(small, 100, V2, 1);
    send(PT_START, small, IMAGE_HEADER_SIZE);
    memset(p, 0, sizeof p);
    send(PT_DATA, p, 4 + 50);
    CHECK_ACK();
    ops = host_flash_op_count();
    memcpy(p, &off, 4);
    send(PT_DATA, p, 4 + 51);                       /* one byte too many */
    CHECK_NACK(ST_BAD_SIZE);
    CHECK_EQ(host_flash_op_count(), ops);
    send(PT_DATA, p, 4);                            /* no data at all */
    CHECK_NACK(ST_BAD_SIZE);
}

TEST(end_with_missing_bytes_fails)
{
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    start(0);
    data_range(0, APP - 10);
    send(PT_END, NULL, 0);
    CHECK_NACK(ST_BAD_SIZE);
    CHECK_EQ(stored_state(1), SLOT_EMPTY);
    CHECK(image_validate_slot(1, NULL) != ST_OK);
}

TEST(end_detects_corruption_and_leaves_no_header)
{
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    start(0);
    img[IMAGE_HEADER_SIZE + 5000] ^= 0x04;          /* damaged on the way */
    data_range(0, APP);
    send(PT_END, NULL, 0);
    CHECK_NACK(ST_BAD_IMAGE_CRC);
    CHECK_EQ(stored_state(1), SLOT_EMPTY);
    for (uint32_t i = 0; i < IMAGE_HEADER_SIZE; i++)
        CHECK_EQ(*host_flash_ptr(SLOT_B_BASE + i), 0xFF);
    CHECK_EQ(image_validate_slot(0, NULL), ST_OK);
}

TEST(end_rejects_image_with_bad_vectors)
{
    uint32_t pc = 0x12345678;
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    memcpy(img + IMAGE_HEADER_SIZE + 4, &pc, 4);
    fx_reseal(img);
    start(0);
    data_range(0, APP);
    send(PT_END, NULL, 0);
    CHECK_NACK(ST_BAD_VECTORS);
    CHECK_EQ(stored_state(1), SLOT_EMPTY);
    CHECK_EQ(*host_flash_ptr(SLOT_B_BASE), 0xFF);
}

TEST(abort_discards_transfer_and_keeps_confirmed_image)
{
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    start(0);
    data_range(0, 3 * CHUNK);
    send(PT_ABORT, NULL, 0);
    CHECK_ACK();
    CHECK_EQ(stored_state(1), SLOT_EMPTY);
    CHECK_EQ(stored_state(0), SLOT_CONFIRMED);
    CHECK_EQ(image_validate_slot(0, NULL), ST_OK);
    data(3 * CHUNK, 10);
    CHECK_NACK(ST_NOT_STARTED);
}

TEST(trial_slot_can_be_overwritten)
{
    device(V1, V2);
    m.slot_state[1] = SLOT_TRIAL;
    m.trial_attempts_left = 1;
    meta_store(&m);
    fx_make_image(img, APP, IMAGE_VERSION(1, 2, 0), 1);
    start(0);
    CHECK_ACK();
    CHECK_EQ(stored_state(1), SLOT_EMPTY);
    data_range(0, APP);
    send(PT_END, NULL, 0);
    CHECK_ACK();
    CHECK_EQ(stored_state(1), SLOT_NEW);
}

TEST(restarting_a_transfer_begins_from_offset_zero)
{
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    start(0);
    data_range(0, 2 * CHUNK);
    start(0);
    CHECK_ACK();
    data(2 * CHUNK, 10);
    CHECK_NACK(ST_BAD_OFFSET);
    data_range(0, APP);
    send(PT_END, NULL, 0);
    CHECK_ACK();
}

TEST(flash_failures_are_reported)
{
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    host_flash_fail_after(0);
    start(0);
    CHECK_NACK(ST_FLASH_ERASE_FAILED);
    host_flash_fail_after(-1);
    data(0, 10);
    CHECK_NACK(ST_NOT_STARTED);

    start(0);
    CHECK_ACK();
    host_flash_fail_after(0);
    data(0, 10);
    CHECK_NACK(ST_FLASH_WRITE_FAILED);
}

TEST(boot_leaves_update_mode)
{
    device(V1, 0);
    send(PT_BOOT, NULL, 0);
    CHECK_ACK();
    CHECK(leave);
}

TEST(unknown_request_is_rejected)
{
    device(V1, 0);
    send(0x55, NULL, 0);
    CHECK_NACK(ST_BAD_SEQUENCE);
    CHECK(!leave);
}

TEST(long_erase_feeds_the_watchdog)
{
    int feeds;
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    feeds = host_wdt_feeds();
    start(0);
    CHECK(host_wdt_feeds() - feeds >= (int)(SLOT_SIZE / FLASH_SECTOR_SIZE));
}

TEST_MAIN()
