/* Bootloader entry point: decides what to boot, serves firmware updates
 * over the UART, and falls back to recovery when nothing can be booted. */
#include <stdbool.h>
#include <stddef.h>
#include "boot/log.h"
#include "core/image.h"
#include "core/meta.h"
#include "core/proto.h"
#include "core/shared.h"
#include "core/slot.h"
#include "core/update.h"
#include "hal/hal.h"

#define BOOT_WINDOW_MS    300u      /* wait for a host after every reset */
#define UPDATE_IDLE_MS    10000u    /* give up on a silent host */
#define WDT_TIMEOUT_MS    2000u

static const uint8_t bl_version[3] = { 1, 0, 0 };

static void send_frame(const frame_t *f)
{
    static uint8_t wire[PROTO_MAX_PAYLOAD + PROTO_OVERHEAD];
    uint32_t n = proto_encode(wire, f->type, f->seq, f->payload, f->len);

    for (uint32_t i = 0; i < n; i++)
        hal_uart_putc(wire[i]);
}

/* Serves update requests until the host sends BOOT or stays silent for
 * idle_ms. In recovery mode there is nothing to fall back to, so silence
 * never ends the wait. */
static void update_mode(meta_t *m, uint32_t idle_ms, bool recovery)
{
    static proto_rx_t rx;
    static frame_t rsp;
    update_t u;
    uint32_t last_activity = hal_time_ms();

    update_init(&u, m, bl_version);
    proto_rx_init(&rx);

    for (;;) {
        uint8_t b;
        int r;

        hal_wdt_feed();
        if (hal_uart_getc(&b, 10) < 0) {
            if (!recovery && hal_time_ms() - last_activity >= idle_ms)
                return;
            continue;
        }
        r = proto_rx_byte(&rx, b);
        if (r == 0)
            continue;
        if (r < 0) {
            rsp.type = PT_NACK;
            rsp.seq = rx.f.seq;
            rsp.len = 4;
            rsp.payload[0] = ST_BAD_FRAME_CRC;
            rsp.payload[1] = rsp.payload[2] = rsp.payload[3] = 0;
            send_frame(&rsp);
            continue;
        }
        /* A host is talking to us: from now on allow it the long timeout. */
        idle_ms = UPDATE_IDLE_MS;
        if (update_handle(&u, &rx.f, &rsp)) {
            send_frame(&rsp);
            return;
        }
        send_frame(&rsp);
        last_activity = hal_time_ms();
    }
}

static void log_boot(status_t st, const boot_choice_t *c, const meta_t *m, uint32_t cause)
{
    log_str("BOOT status=");
    log_str(status_name(st));
    if (c) {
        log_str(c->slot == 0 ? " slot=A ver=" : " slot=B ver=");
        log_version(c->hdr.version);
    } else {
        log_str(" slot=- ver=-");
    }
    log_str(" attempts=");
    log_dec(m->trial_attempts_left);
    log_str(cause == HAL_RESET_WDT ? " reset=WDT" : cause == HAL_RESET_SOFT ? " reset=SOFT" : " reset=POR");
    log_str("\r\n");
}

static void start_image(const boot_choice_t *c, const meta_t *m)
{
    SHARED->boot_slot = (uint32_t)c->slot;
    SHARED->boot_slot_state = m->slot_state[c->slot];
    SHARED->boot_version = c->hdr.version;
    SHARED->run_marker = SHARED_RUN_APP;

    /* From here on the application must prove it is alive. */
    hal_wdt_start(WDT_TIMEOUT_MS);
    hal_start_app(slot_base(c->slot) + IMAGE_HEADER_SIZE);
}

int main(void)
{
    meta_t m;
    bool dirty = false;
    uint32_t cause, request;
    uint32_t window = BOOT_WINDOW_MS;

    hal_init();
    hal_uart_init();
    cause = hal_reset_cause();

    request = SHARED->request;
    SHARED->request = SHARED_REQ_NONE;

    if (!meta_load(&m)) {
        meta_rebuild(&m);
        dirty = true;
    }
    if (request == SHARED_REQ_CONFIRM)
        slot_confirm_active(&m, &dirty);
    if (dirty && meta_store(&m) == ST_OK)
        dirty = false;
    if (request == SHARED_REQ_STAY)
        window = UPDATE_IDLE_MS;

    for (;;) {
        boot_choice_t c;

        update_mode(&m, window, false);
        window = BOOT_WINDOW_MS;

        if (slot_select(&m, &c, &dirty)) {
            status_t st = c.status;

            if (st == ST_OK && cause == HAL_RESET_WDT)
                st = ST_WDT_RESET;      /* a confirmed image hung and was reset */
            if (m.active_slot != c.slot || m.last_boot_status != (uint32_t)st) {
                m.active_slot = (uint8_t)c.slot;
                m.last_boot_status = (uint32_t)st;
                dirty = true;
            }
            if (dirty)
                meta_store(&m);
            log_boot(st, &c, &m, cause);
            start_image(&c, &m);
        }

        if (dirty || m.last_boot_status != ST_NO_VALID_IMAGE) {
            m.last_boot_status = ST_NO_VALID_IMAGE;
            meta_store(&m);
            dirty = false;
        }
        log_boot(ST_NO_VALID_IMAGE, NULL, &m, cause);
        hal_wdt_start(WDT_TIMEOUT_MS);
        update_mode(&m, 0, true);
    }
}
