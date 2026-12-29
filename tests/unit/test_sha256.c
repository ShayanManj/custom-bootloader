#include <string.h>
#include "test.h"
#include "core/layout.h"
#include "core/sha256.h"
#include "hal/hal.h"
#include "hal/host/hal_host.h"

static int hex_eq(const uint8_t digest[SHA256_SIZE], const char *hex)
{
    char text[2 * SHA256_SIZE + 1];
    for (unsigned i = 0; i < SHA256_SIZE; i++)
        snprintf(text + 2 * i, 3, "%02x", digest[i]);
    return strcmp(text, hex) == 0;
}

/* FIPS 180-4 example messages. */
TEST(sha256_matches_standard_vectors)
{
    uint8_t d[SHA256_SIZE];

    sha256("", 0, d);
    CHECK(hex_eq(d, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    sha256("abc", 3, d);
    CHECK(hex_eq(d, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, d);
    CHECK(hex_eq(d, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
}

/* Padding takes a second block when fewer than 9 bytes are free in the last
 * one: lengths 55, 56 and 64 are the edges. */
TEST(sha256_handles_padding_edges)
{
    static const struct { unsigned len; const char *hex; } cases[] = {
        { 55, "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318" },
        { 56, "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a" },
        { 64, "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb" },
        { 1000, "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3" },
    };
    static uint8_t msg[1000];
    uint8_t d[SHA256_SIZE];

    memset(msg, 'a', sizeof msg);
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        sha256(msg, cases[i].len, d);
        CHECK(hex_eq(d, cases[i].hex));
    }
}

TEST(sha256_can_be_computed_in_pieces)
{
    static uint8_t msg[1000];
    uint8_t whole[SHA256_SIZE], pieces[SHA256_SIZE];
    sha256_t s;

    for (unsigned i = 0; i < sizeof msg; i++)
        msg[i] = (uint8_t)(i * 13 + 1);
    sha256(msg, sizeof msg, whole);
    sha256_init(&s);
    for (unsigned off = 0, n = 1; off < sizeof msg; off += n, n = n * 3 % 97 + 1) {
        if (n > sizeof msg - off)
            n = sizeof msg - off;
        sha256_update(&s, msg + off, n);
    }
    sha256_final(&s, pieces);
    CHECK(memcmp(whole, pieces, SHA256_SIZE) == 0);
}

TEST(sha256_flash_matches_sha256_of_same_bytes)
{
    uint8_t buf[300], a[SHA256_SIZE], b[SHA256_SIZE];
    for (unsigned i = 0; i < sizeof buf; i++)
        buf[i] = (uint8_t)(i * 7 + 3);
    host_flash_reset(0xFF);
    CHECK_EQ(hal_flash_write(SLOT_A_BASE + 5, buf, sizeof buf), 0);
    sha256(buf, sizeof buf, a);
    sha256_flash(SLOT_A_BASE + 5, sizeof buf, b);
    CHECK(memcmp(a, b, SHA256_SIZE) == 0);
}

TEST_MAIN()
