/* Demo application. It shows the application's side of the contract with
 * the bootloader: feed the watchdog, confirm a new image once it is known
 * to work, and hand control back to the bootloader on request.
 *
 * Built with -DAPP_NOCONFIRM it simulates a broken update: it starts, never
 * confirms and never feeds the watchdog, so the bootloader rolls it back.
 */
#include "boot/log.h"
#include "core/meta.h"
#include "core/shared.h"
#include "hal/hal.h"

#define ENTER_BOOTLOADER_CMD 'U'

static void banner(void)
{
    uint32_t state = SHARED->boot_slot_state;

    log_str("APP v");
    log_dec(APP_VERSION_MAJOR);
    log_str(".");
    log_dec(APP_VERSION_MINOR);
    log_str(".");
    log_dec(APP_VERSION_PATCH);
    log_str(SHARED->boot_slot == 0 ? " slot=A" : " slot=B");
    log_str(state == SLOT_TRIAL ? " state=TRIAL\r\n" : " state=CONFIRMED\r\n");
}

int main(void)
{
    hal_init();
    hal_uart_init();
    hal_wdt_feed();
    banner();

#ifdef APP_NOCONFIRM
    for (;;)
        ;
#else
    /* A real application would run its self-tests here. Having got this
     * far is this one's proof that the image works. */
    if (SHARED->boot_slot_state == SLOT_TRIAL) {
        SHARED->request = SHARED_REQ_CONFIRM;
        hal_system_reset();
    }

    uint32_t last_tick = hal_time_ms();
    for (;;) {
        uint8_t c;

        hal_wdt_feed();
        if (hal_uart_getc(&c, 100) == 0 && c == ENTER_BOOTLOADER_CMD) {
            SHARED->request = SHARED_REQ_STAY;
            hal_system_reset();
        }
        if (hal_time_ms() - last_tick >= 1000u) {
            last_tick += 1000u;
            log_str("tick\r\n");
        }
    }
#endif
}
