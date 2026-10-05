/* Bootloader entry point: decides what to boot, serves firmware updates
 * over the UART, and falls back to recovery when nothing can be booted. */
#include <stdbool.h>
#include <stddef.h>
#include "boot/log.h"
#include "core/image.h"
#include "core/meta.h"
#include "core/shared.h"
#include "core/slot.h"
#include "core/update.h"
#include "hal/hal.h"

#define BOOT_WINDOW_MS    300u      /* wait for a host after every reset */
#define WDT_TIMEOUT_MS    2000u

static const uint8_t bl_version[3] = { 1, 0, 0 };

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
    hal_start_app(slot_base(c->slot) + IMAGE_APP_OFFSET);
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
    /* Before a host can start an update, make sure the images we believe
     * are good really are: the update overwrites the other slot. */
    slot_check_confirmed(&m, &dirty);
    if (dirty && meta_store(&m) == ST_OK)
        dirty = false;
    if (request == SHARED_REQ_STAY)
        window = UPDATE_IDLE_MS;

    for (;;) {
        boot_choice_t c;

        update_serve(&m, bl_version, window, false);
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
        update_serve(&m, bl_version, 0, true);
    }
}
