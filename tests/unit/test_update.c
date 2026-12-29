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
static uint8_t img[IMAGE_HEADER_SIZE + APP + IMAGE_SIG_SIZE];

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
    host_uart_reset();
}

/* --- helpers for update_serve(), which talks over the (simulated) UART --- */

static void wire_request(uint8_t type, uint8_t s, const void *payload, uint16_t len)
{
    uint8_t w[PROTO_MAX_PAYLOAD + PROTO_OVERHEAD];
    host_uart_feed(w, proto_encode(w, type, s, payload, len));
}

/* Decodes what the device sent; returns the number of frames. */
static int wire_replies(frame_t *out, int max)
{
    static uint8_t raw[8192];
    proto_rx_t rx;
    uint32_t n = host_uart_take(raw, sizeof raw);
    int count = 0;

    proto_rx_init(&rx);
    for (uint32_t i = 0; i < n; i++) {
        if (proto_rx_byte(&rx, raw[i]) == 1 && count < max)
            out[count++] = rx.f;
    }
    return count;
}

static void start(uint8_t options)
{
    uint8_t p[UPDATE_START_SIZE + 1];
    fx_start_payload(p, img);
    p[UPDATE_START_SIZE] = options;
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
    CHECK(memcmp(host_flash_ptr(SLOT_B_BASE + IMAGE_SIG_OFFSET), fx_sig(img), IMAGE_SIG_SIZE) == 0);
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
    uint8_t p[UPDATE_START_SIZE];
    fx_make_image(img, APP, V2, 1);
    send(PT_START, p, fx_start_payload(p, img));
    CHECK_ACK();
}

/* --- signatures --- */

/* Both slots hold good images, so START would erase the fallback (slot B).
 * A request that is not signed with our key must not get that far. */
TEST(start_rejects_wrong_key_before_touching_the_slot)
{
    int ops;
    device(V2, V1);
    ops = host_flash_op_count();
    fx_make_image(img, APP, IMAGE_VERSION(2, 0, 0), 1);
    fx_sign_with(img, fx_other_private_key);
    start(0);
    CHECK_NACK(ST_BAD_SIGNATURE);
    start(UPDATE_START_FORCE);
    CHECK_NACK(ST_BAD_SIGNATURE);
    CHECK_EQ(host_flash_op_count(), ops);
    CHECK_EQ(stored_state(1), SLOT_CONFIRMED);
    CHECK_EQ(image_validate_slot(1, NULL), ST_OK);
    data(0, 10);
    CHECK_NACK(ST_NOT_STARTED);
}

TEST(start_rejects_damaged_signature)
{
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    fx_sig(img)[40] ^= 0x01;
    start(0);
    CHECK_NACK(ST_BAD_SIGNATURE);
}

TEST(start_without_signature_is_malformed)
{
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    send(PT_START, img, IMAGE_HEADER_SIZE);         /* the pre-signing request */
    CHECK_NACK(ST_BAD_SIZE);
}

/* The downgrade check compares a version the host supplies. Without the
 * key, a host cannot relabel a genuine old image as a new one. */
TEST(old_image_relabelled_as_new_is_rejected)
{
    image_header_t h;

    device(V2, 0);
    fx_make_image(img, APP, V1, 1);
    memcpy(&h, img, sizeof h);
    h.version = IMAGE_VERSION(3, 0, 0);
    h.header_crc = crc32_update(0, &h, IMAGE_HEADER_SIZE - 4);
    memcpy(img, &h, sizeof h);
    start(0);
    CHECK_NACK(ST_BAD_SIGNATURE);
}

/* A properly signed header, followed by an application it was not signed
 * for. The CRC is matched on purpose (here by signing a wrong hash, which
 * exercises the same check); the hash must still catch it at END. */
TEST(end_rejects_body_that_does_not_match_the_signed_hash)
{
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    img[offsetof(image_header_t, image_hash)] ^= 0x01;
    fx_resign(img);
    start(0);
    CHECK_ACK();
    data_range(0, APP);
    send(PT_END, NULL, 0);
    CHECK_NACK(ST_BAD_IMAGE_HASH);
    CHECK_EQ(stored_state(1), SLOT_EMPTY);
    CHECK(image_validate_slot(1, NULL) != ST_OK);
    CHECK_EQ(image_validate_slot(0, NULL), ST_OK);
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
    static uint8_t small[IMAGE_HEADER_SIZE + 100 + IMAGE_SIG_SIZE];
    uint8_t sp[UPDATE_START_SIZE];
    uint8_t p[4 + 60] = { 0 };
    uint32_t off = 50;
    int ops;
    device(V1, 0);
    fx_make_image(small, 100, V2, 1);
    send(PT_START, sp, fx_start_payload(sp, small));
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
    for (uint32_t i = 0; i < IMAGE_HEADER_SIZE + IMAGE_SIG_SIZE; i++)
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

/* If the ACK for END is lost the host sends END again. The image is
 * already installed, so the answer must be the same ACK. */
TEST(repeated_end_is_acknowledged_again)
{
    device(V1, 0);
    fx_make_image(img, APP, V2, 1);
    start(0);
    data_range(0, APP);
    send(PT_END, NULL, 0);
    CHECK_ACK();
    send(PT_END, NULL, 0);
    CHECK_ACK();
    CHECK_EQ(stored_state(1), SLOT_NEW);

    start(UPDATE_START_FORCE);          /* a new transfer forgets the old result */
    send(PT_ABORT, NULL, 0);
    send(PT_END, NULL, 0);
    CHECK_NACK(ST_NOT_STARTED);
}

TEST(serve_answers_requests_until_boot)
{
    frame_t r[4];
    device(V1, 0);
    wire_request(PT_HELLO, 10, NULL, 0);
    wire_request(PT_BOOT, 11, NULL, 0);
    update_serve(&m, bl_ver, 300, false);
    CHECK_EQ(wire_replies(r, 4), 2);
    CHECK_EQ(r[0].type, PT_ACK);
    CHECK_EQ(r[0].seq, 10);
    CHECK_EQ(r[0].len, 20);
    CHECK_EQ(r[1].seq, 11);
}

TEST(serve_gives_up_after_the_idle_window)
{
    uint32_t t0;
    device(V1, 0);
    t0 = hal_time_ms();
    update_serve(&m, bl_ver, 300, false);
    CHECK(hal_time_ms() - t0 >= 300);
    CHECK(hal_time_ms() - t0 < 400);
}

TEST(serve_waits_longer_once_a_host_has_spoken)
{
    uint32_t t0;
    device(V1, 0);
    wire_request(PT_HELLO, 1, NULL, 0);
    t0 = hal_time_ms();
    update_serve(&m, bl_ver, 300, false);
    CHECK(hal_time_ms() - t0 >= 10000);
}

TEST(serve_in_recovery_mode_waits_for_boot_however_long)
{
    frame_t r[2];
    device(0, 0);
    host_uart_feed_gap(60000);
    wire_request(PT_BOOT, 5, NULL, 0);
    update_serve(&m, bl_ver, 0, true);
    CHECK_EQ(wire_replies(r, 2), 1);
    CHECK(host_wdt_feeds() > 100);
}

TEST(serve_nacks_a_damaged_frame)
{
    uint8_t w[16];
    frame_t r[2];
    uint32_t n;
    device(V1, 0);
    n = proto_encode(w, PT_HELLO, 9, NULL, 0);
    w[n - 1] ^= 0x01;
    host_uart_feed(w, n);
    update_serve(&m, bl_ver, 300, false);
    CHECK_EQ(wire_replies(r, 2), 1);
    CHECK_EQ(r[0].type, PT_NACK);
    CHECK_EQ(r[0].payload[0], ST_BAD_FRAME_CRC);
}

/* A stray frame header announcing a long payload must not eat the frames
 * a host sends later: a pause on the line ends the unfinished frame. */
TEST(serve_drops_unfinished_frame_after_a_pause)
{
    static const uint8_t stray[] = { PROTO_SOF, PT_DATA, 0, 0x00, 0x01 };  /* len 256 */
    frame_t r[2];
    device(V1, 0);
    host_uart_feed(stray, sizeof stray);
    host_uart_feed_gap(200);
    wire_request(PT_HELLO, 21, NULL, 0);
    update_serve(&m, bl_ver, 300, false);
    CHECK_EQ(wire_replies(r, 2), 1);
    CHECK_EQ(r[0].type, PT_ACK);
    CHECK_EQ(r[0].seq, 21);
}

/* Bytes arriving without a pause (a chatty peer, a floating RX line) must
 * not hold the device in the bootloader. */
TEST(serve_idle_window_ends_despite_continuous_noise)
{
    static uint8_t noise[6000];
    uint32_t t0;
    device(V1, 0);
    for (unsigned i = 0; i < sizeof noise; i++)
        noise[i] = (uint8_t)(i * 37u + 11u) | 0x01u;
    for (unsigned i = 0; i < sizeof noise; i++) {
        if (noise[i] == PROTO_SOF)
            noise[i] = 0x33;
    }
    host_uart_feed(noise, sizeof noise);
    host_uart_set_byte_ms(1);
    t0 = hal_time_ms();
    update_serve(&m, bl_ver, 300, false);
    CHECK(hal_time_ms() - t0 < 500);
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
