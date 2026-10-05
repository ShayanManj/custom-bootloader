#ifndef CRC_H
#define CRC_H

#include <stdint.h>

/* CRC-32 (IEEE 802.3, same as zlib). Pass 0 to start, or a previous result
 * to continue over more data. */
uint32_t crc32_update(uint32_t crc, const void *data, uint32_t len);

/* CRC-32 over a flash range, read through the HAL. Feeds the watchdog as
 * it goes. */
uint32_t crc32_flash(uint32_t addr, uint32_t len);

/* CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF). */
uint16_t crc16_ccitt(const void *data, uint32_t len);

/* Continues a CRC-16 over more data; start with CRC16_INIT. */
#define CRC16_INIT 0xFFFFu
uint16_t crc16_ccitt_update(uint16_t crc, const void *data, uint32_t len);

#endif
