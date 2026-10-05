#include <stddef.h>
#include "core/update.h"
#include "core/crc.h"
#include "core/slot.h"
#include "hal/hal.h"

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void copy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = dst;
    const uint8_t *s = src;
    while (n--)
        *d++ = *s++;
}

static void ack(frame_t *rsp)
{
    rsp->type = PT_ACK;
    rsp->len = 0;
}

static void ack32(frame_t *rsp, uint32_t v)
{
    rsp->type = PT_ACK;
    rsp->len = 4;
    put32(rsp->payload, v);
}

static void nack(frame_t *rsp, status_t st)
{
    rsp->type = PT_NACK;
    rsp->len = 4;
    put32(rsp->payload, (uint32_t)st);
}

void update_init(update_t *u, meta_t *m, const uint8_t bl_version[3])
{
    u->meta = m;
    u->bl_version = bl_version;
    u->active = false;
    u->slot = 0;
    u->next_offset = 0;
    u->last_len = 0;
}

static void handle_hello(update_t *u, frame_t *rsp)
{
    const meta_t *m = u->meta;
    uint8_t *p = rsp->payload;

    p[0] = PROTO_VERSION;
    p[1] = u->bl_version[0];
    p[2] = u->bl_version[1];
    p[3] = u->bl_version[2];
    p[4] = m->slot_state[0];
    p[5] = m->slot_state[1];
    p[6] = (uint8_t)slot_update_target(m);
    p[7] = m->active_slot;
    put32(p + 8, slot_version(0));
    put32(p + 12, slot_version(1));
    put32(p + 16, m->last_boot_status);
    rsp->type = PT_ACK;
    rsp->len = 20;
}

static void handle_start(update_t *u, const frame_t *req, frame_t *rsp)
{
    meta_t *m = u->meta;
    image_header_t h;
    uint8_t options = 0;
    uint32_t confirmed;
    uint32_t base;
    status_t st;
    int slot;

    u->active = false;                  /* a new START replaces any transfer in progress */

    if (req->len == IMAGE_HEADER_SIZE + 1u) {
        options = req->payload[IMAGE_HEADER_SIZE];
    } else if (req->len != IMAGE_HEADER_SIZE) {
        nack(rsp, ST_BAD_SIZE);
        return;
    }
    copy(&h, req->payload, sizeof h);

    slot = slot_update_target(m);
    st = image_check_header(&h, slot);
    if (st != ST_OK) {
        nack(rsp, st);
        return;
    }
    if (!(options & UPDATE_START_FORCE) && slot_confirmed_version(m, &confirmed) &&
        h.version <= confirmed) {
        nack(rsp, ST_VERSION_REJECTED);
        return;
    }

    /* Record that the slot no longer holds an image before erasing it, so
     * that a power cut during the transfer cannot leave metadata pointing
     * at a half-written slot. */
    if (m->slot_state[slot] != SLOT_EMPTY) {
        m->slot_state[slot] = SLOT_EMPTY;
        st = meta_store(m);
        if (st != ST_OK) {
            nack(rsp, st);
            return;
        }
    }

    base = slot_base(slot);
    for (uint32_t off = 0; off < SLOT_SIZE; off += FLASH_SECTOR_SIZE) {
        hal_wdt_feed();
        if (hal_flash_erase(base + off, FLASH_SECTOR_SIZE) < 0) {
            nack(rsp, ST_FLASH_ERASE_FAILED);
            return;
        }
    }

    u->active = true;
    u->slot = slot;
    u->hdr = h;
    u->next_offset = 0;
    u->last_len = 0;
    ack(rsp);
}

static void handle_data(update_t *u, const frame_t *req, frame_t *rsp)
{
    uint32_t offset, n;

    if (!u->active) {
        nack(rsp, ST_NOT_STARTED);
        return;
    }
    if (req->len <= 4u) {
        nack(rsp, ST_BAD_SIZE);
        return;
    }
    offset = get32(req->payload);
    n = req->len - 4u;

    /* The previous chunk again: the host did not see our ACK. Acknowledge
     * it without touching flash. */
    if (u->last_len != 0 && n == u->last_len && offset == u->next_offset - u->last_len) {
        ack32(rsp, u->next_offset);
        return;
    }
    if (offset != u->next_offset) {
        nack(rsp, ST_BAD_OFFSET);
        return;
    }
    if (n > u->hdr.size - u->next_offset) {
        nack(rsp, ST_BAD_SIZE);
        return;
    }
    if (hal_flash_write(slot_base(u->slot) + IMAGE_HEADER_SIZE + offset, req->payload + 4, n) < 0) {
        u->active = false;
        nack(rsp, ST_FLASH_WRITE_FAILED);
        return;
    }
    u->next_offset += n;
    u->last_len = n;
    ack32(rsp, u->next_offset);
}

static void handle_end(update_t *u, frame_t *rsp)
{
    uint32_t base = slot_base(u->slot);
    status_t st;

    if (!u->active) {
        nack(rsp, ST_NOT_STARTED);
        return;
    }
    u->active = false;

    if (u->next_offset != u->hdr.size) {
        nack(rsp, ST_BAD_SIZE);
        return;
    }
    hal_wdt_feed();
    if (crc32_flash(base + IMAGE_HEADER_SIZE, u->hdr.size) != u->hdr.image_crc) {
        nack(rsp, ST_BAD_IMAGE_CRC);
        return;
    }
    /* The header goes in last: until this write the slot cannot pass
     * validation, whatever the body contains. */
    if (hal_flash_write(base, &u->hdr, sizeof u->hdr) < 0) {
        nack(rsp, ST_FLASH_WRITE_FAILED);
        return;
    }
    st = image_validate_slot(u->slot, NULL);
    if (st != ST_OK) {
        hal_flash_erase(base, FLASH_SECTOR_SIZE);
        nack(rsp, st);
        return;
    }

    u->meta->slot_state[u->slot] = SLOT_NEW;
    st = meta_store(u->meta);
    if (st != ST_OK) {
        u->meta->slot_state[u->slot] = SLOT_EMPTY;
        nack(rsp, st);
        return;
    }
    ack(rsp);
}

bool update_handle(update_t *u, const frame_t *req, frame_t *rsp)
{
    rsp->seq = req->seq;

    switch (req->type) {
    case PT_HELLO:
        handle_hello(u, rsp);
        break;
    case PT_START:
        handle_start(u, req, rsp);
        break;
    case PT_DATA:
        handle_data(u, req, rsp);
        break;
    case PT_END:
        handle_end(u, rsp);
        break;
    case PT_ABORT:
        u->active = false;              /* the slot was marked EMPTY by START */
        ack(rsp);
        break;
    case PT_BOOT:
        u->active = false;
        ack(rsp);
        return true;
    default:
        nack(rsp, ST_BAD_SEQUENCE);
        break;
    }
    return false;
}
