/* SHA-256 (FIPS 180-4). */
#ifndef SHA256_H
#define SHA256_H

#include <stdint.h>

#define SHA256_SIZE 32u

typedef struct {
    uint32_t state[8];
    uint8_t  block[64];
    uint32_t total;          /* bytes hashed so far; inputs here are far below 4 GB */
} sha256_t;

void sha256_init(sha256_t *s);
void sha256_update(sha256_t *s, const void *data, uint32_t len);
void sha256_final(sha256_t *s, uint8_t out[SHA256_SIZE]);

/* One call for data that is already in memory. */
void sha256(const void *data, uint32_t len, uint8_t out[SHA256_SIZE]);

/* SHA-256 over a flash range, read through the HAL. Feeds the watchdog as
 * it goes. */
void sha256_flash(uint32_t addr, uint32_t len, uint8_t out[SHA256_SIZE]);

#endif
