#include "core/proto.h"
#include "core/crc.h"

enum { RX_SOF, RX_TYPE, RX_SEQ, RX_LEN0, RX_LEN1, RX_PAYLOAD, RX_CRC0, RX_CRC1 };

static uint16_t frame_crc(uint8_t type, uint8_t seq, const void *payload, uint16_t len)
{
    const uint8_t head[4] = { type, seq, (uint8_t)(len & 0xFFu), (uint8_t)(len >> 8) };
    uint16_t crc = crc16_ccitt_update(CRC16_INIT, head, sizeof head);
    return crc16_ccitt_update(crc, payload, len);
}

void proto_rx_init(proto_rx_t *rx)
{
    rx->state = RX_SOF;
    rx->idx = 0;
}

int proto_rx_byte(proto_rx_t *rx, uint8_t b)
{
    switch (rx->state) {
    case RX_SOF:
        if (b == PROTO_SOF)
            rx->state = RX_TYPE;
        break;
    case RX_TYPE:
        rx->f.type = b;
        rx->state = RX_SEQ;
        break;
    case RX_SEQ:
        rx->f.seq = b;
        rx->state = RX_LEN0;
        break;
    case RX_LEN0:
        rx->f.len = b;
        rx->state = RX_LEN1;
        break;
    case RX_LEN1:
        rx->f.len |= (uint16_t)(b << 8);
        rx->idx = 0;
        if (rx->f.len > PROTO_MAX_PAYLOAD)
            rx->state = RX_SOF;         /* cannot be a real frame; resynchronise */
        else
            rx->state = rx->f.len ? RX_PAYLOAD : RX_CRC0;
        break;
    case RX_PAYLOAD:
        rx->f.payload[rx->idx++] = b;
        if (rx->idx == rx->f.len)
            rx->state = RX_CRC0;
        break;
    case RX_CRC0:
        rx->crc_rx = b;
        rx->state = RX_CRC1;
        break;
    case RX_CRC1:
        rx->crc_rx |= (uint16_t)(b << 8);
        rx->state = RX_SOF;
        if (rx->crc_rx == frame_crc(rx->f.type, rx->f.seq, rx->f.payload, rx->f.len))
            return 1;
        return -1;
    }
    return 0;
}

uint32_t proto_encode(uint8_t *out, uint8_t type, uint8_t seq, const void *payload, uint16_t len)
{
    const uint8_t *p = payload;
    uint16_t crc = frame_crc(type, seq, payload, len);
    uint32_t n = 0;

    out[n++] = PROTO_SOF;
    out[n++] = type;
    out[n++] = seq;
    out[n++] = (uint8_t)(len & 0xFFu);
    out[n++] = (uint8_t)(len >> 8);
    for (uint16_t i = 0; i < len; i++)
        out[n++] = p[i];
    out[n++] = (uint8_t)(crc & 0xFFu);
    out[n++] = (uint8_t)(crc >> 8);
    return n;
}
