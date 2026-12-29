/* UART update protocol framing.
 *
 *   SOF(0xA5) | type | seq | len (2, LE) | payload (len) | crc16 (2, LE)
 *
 * The CRC is CRC-16/CCITT-FALSE over type, seq, len and payload.
 */
#ifndef PROTO_H
#define PROTO_H

#include <stdint.h>

#define PROTO_SOF         0xA5u
#define PROTO_MAX_PAYLOAD 256u
#define PROTO_OVERHEAD    7u
#define PROTO_VERSION     2u

enum {
    PT_HELLO = 0x01,
    PT_START = 0x02,
    PT_DATA  = 0x03,
    PT_END   = 0x04,
    PT_ABORT = 0x05,
    PT_BOOT  = 0x06,
    PT_ACK   = 0x80,
    PT_NACK  = 0x81,
};

typedef struct {
    uint8_t  type;
    uint8_t  seq;
    uint16_t len;
    uint8_t  payload[PROTO_MAX_PAYLOAD];
} frame_t;

typedef struct {
    uint8_t  state;
    uint16_t idx;
    uint16_t crc_rx;
    frame_t  f;
} proto_rx_t;

void proto_rx_init(proto_rx_t *rx);

/* Feeds one received byte to the parser. Returns 1 when rx->f holds a
 * complete, valid frame; 0 when more bytes are needed; -1 when a frame was
 * received with a bad CRC and dropped. */
int proto_rx_byte(proto_rx_t *rx, uint8_t b);

/* Encodes a frame into out, which must hold len + PROTO_OVERHEAD bytes.
 * Returns the number of bytes written. */
uint32_t proto_encode(uint8_t *out, uint8_t type, uint8_t seq, const void *payload, uint16_t len);

#endif
