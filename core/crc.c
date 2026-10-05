#include "core/crc.h"
#include "hal/hal.h"

/* Bitwise implementations: slower than table-driven ones, but they cost no
 * flash for tables and the bootloader checksums at most 256 KB per boot. */

uint32_t crc32_update(uint32_t crc, const void *data, uint32_t len)
{
    const uint8_t *p = data;

    crc = ~crc;
    while (len--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

uint32_t crc32_flash(uint32_t addr, uint32_t len)
{
    uint8_t buf[64];
    uint32_t crc = 0;

    while (len > 0) {
        uint32_t n = len < sizeof buf ? len : sizeof buf;
        hal_wdt_feed();                 /* a full slot takes a while to checksum */
        hal_flash_read(addr, buf, n);
        crc = crc32_update(crc, buf, n);
        addr += n;
        len -= n;
    }
    return crc;
}

uint16_t crc16_ccitt(const void *data, uint32_t len)
{
    return crc16_ccitt_update(CRC16_INIT, data, len);
}

uint16_t crc16_ccitt_update(uint16_t crc, const void *data, uint32_t len)
{
    const uint8_t *p = data;

    while (len--) {
        crc ^= (uint16_t)(*p++ << 8);
        for (int i = 0; i < 8; i++)
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
    }
    return crc;
}
