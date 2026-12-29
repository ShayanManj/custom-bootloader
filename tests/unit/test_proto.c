#include <stdlib.h>
#include <string.h>
#include "test.h"
#include "core/crc.h"
#include "core/proto.h"

static uint8_t wire[PROTO_MAX_PAYLOAD + PROTO_OVERHEAD];
static uint8_t payload[PROTO_MAX_PAYLOAD];

/* Feeds bytes and returns how many complete frames came out. */
static int feed(proto_rx_t *rx, const uint8_t *data, uint32_t len)
{
    int frames = 0;
    for (uint32_t i = 0; i < len; i++) {
        if (proto_rx_byte(rx, data[i]) == 1)
            frames++;
    }
    return frames;
}

static uint32_t good_frame(uint8_t seq)
{
    return proto_encode(wire, PT_DATA, seq, "hello", 5);
}

TEST(encoded_frame_parses_back_for_all_payload_sizes)
{
    static const uint16_t sizes[] = { 0, 1, 255, 256 };
    proto_rx_t rx;
    proto_rx_init(&rx);
    for (unsigned s = 0; s < 4; s++) {
        uint32_t n;
        for (unsigned i = 0; i < sizes[s]; i++)
            payload[i] = (uint8_t)(i + s);
        n = proto_encode(wire, PT_DATA, (uint8_t)(40 + s), payload, sizes[s]);
        CHECK_EQ(n, sizes[s] + PROTO_OVERHEAD);
        for (uint32_t i = 0; i < n; i++)
            CHECK_EQ(proto_rx_byte(&rx, wire[i]), i == n - 1 ? 1 : 0);
        CHECK_EQ(rx.f.type, PT_DATA);
        CHECK_EQ(rx.f.seq, 40 + s);
        CHECK_EQ(rx.f.len, sizes[s]);
        CHECK(memcmp(rx.f.payload, payload, sizes[s]) == 0);
    }
}

TEST(wire_format_is_as_documented)
{
    static const uint8_t body[] = { PT_HELLO, 7, 0, 0 };
    uint16_t crc = crc16_ccitt(body, sizeof body);
    CHECK_EQ(proto_encode(wire, PT_HELLO, 7, NULL, 0), 7);
    CHECK_EQ(wire[0], 0xA5);
    CHECK(memcmp(wire + 1, body, 4) == 0);
    CHECK_EQ(wire[5], crc & 0xFF);
    CHECK_EQ(wire[6], crc >> 8);

    CHECK_EQ(proto_encode(wire, PT_DATA, 1, "ab", 2), 9);
    CHECK_EQ(wire[3], 2);
    CHECK_EQ(wire[4], 0);
    CHECK_EQ(wire[5], 'a');
}

TEST(corrupted_frame_is_dropped_and_next_one_parses)
{
    proto_rx_t rx;
    uint32_t n = good_frame(1);
    int saw_error = 0;
    proto_rx_init(&rx);
    wire[6] ^= 0x10;
    for (uint32_t i = 0; i < n; i++) {
        int r = proto_rx_byte(&rx, wire[i]);
        CHECK(r != 1);
        saw_error |= (r == -1);
    }
    CHECK(saw_error);
    n = good_frame(2);
    CHECK_EQ(feed(&rx, wire, n), 1);
    CHECK_EQ(rx.f.seq, 2);
}

TEST(random_noise_before_a_frame_is_ignored)
{
    proto_rx_t rx;
    uint32_t n;
    proto_rx_init(&rx);
    srand(42);
    for (int i = 0; i < 1000; i++) {
        uint8_t b = (uint8_t)rand();
        if (b == PROTO_SOF)
            b = 0;
        CHECK_EQ(proto_rx_byte(&rx, b), 0);
    }
    n = good_frame(3);
    CHECK_EQ(feed(&rx, wire, n), 1);
}

TEST(oversized_length_resynchronises_immediately)
{
    static const uint8_t bad[] = { PROTO_SOF, PT_DATA, 0, 0x01, 0x01 };   /* len 257 */
    proto_rx_t rx;
    uint32_t n;
    proto_rx_init(&rx);
    CHECK_EQ(feed(&rx, bad, sizeof bad), 0);
    n = good_frame(4);
    CHECK_EQ(feed(&rx, wire, n), 1);
    CHECK_EQ(rx.f.seq, 4);
}

TEST(parser_recovers_after_truncated_frame)
{
    proto_rx_t rx;
    uint32_t n = good_frame(5);
    int frames;
    proto_rx_init(&rx);
    feed(&rx, wire, 5);                 /* header only, then the sender dies */
    frames = feed(&rx, wire, n);
    frames += feed(&rx, wire, n);
    CHECK(frames >= 1);
}

TEST(noise_containing_sof_does_not_block_later_frames)
{
    proto_rx_t rx;
    uint32_t n;
    int frames = 0;
    proto_rx_init(&rx);
    srand(7);
    for (int i = 0; i < 4000; i++)
        proto_rx_byte(&rx, (uint8_t)rand());
    n = good_frame(6);
    for (int i = 0; i < 3; i++)         /* a host retries a few times */
        frames += feed(&rx, wire, n);
    CHECK(frames >= 1);
}

TEST(back_to_back_frames_both_parse)
{
    uint8_t two[64];
    proto_rx_t rx;
    uint32_t n = good_frame(8);
    memcpy(two, wire, n);
    memcpy(two + n, wire, n);
    proto_rx_init(&rx);
    CHECK_EQ(feed(&rx, two, 2 * n), 2);
}

TEST_MAIN()
