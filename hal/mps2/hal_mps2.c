/* HAL backend for the ARM MPS2 AN385 board as emulated by QEMU.
 *
 * The board has no flash: its code memory is RAM. This backend applies real
 * flash rules to that memory (sector erase, writes that only clear bits,
 * protected bootloader region) so that the code above it behaves exactly as
 * it must on a device with real flash.
 */
#include <stddef.h>
#include "core/layout.h"
#include "core/shared.h"
#include "hal/hal.h"
#include "hal/mps2/mps2.h"

static volatile uint32_t ticks_ms;

void SysTick_Handler(void)
{
    ticks_ms++;
}

/* The first watchdog expiry raises NMI, the second one resets. Nothing is
 * done here on purpose: clearing the interrupt would restart the watchdog
 * and keep a hung system alive. */
void NMI_Handler(void)
{
}

void hal_init(void)
{
    if (SHARED->magic != SHARED_MAGIC) {        /* power-on: contents undefined */
        SHARED->request = SHARED_REQ_NONE;
        SHARED->run_marker = SHARED_RUN_NONE;
        SHARED->boot_slot = 0;
        SHARED->boot_slot_state = 0;
        SHARED->boot_version = 0;
        SHARED->magic = SHARED_MAGIC;
    }

    ticks_ms = 0;
    SYST_RVR = SYSCLK_HZ / 1000u - 1u;
    SYST_CVR = 0;
    SYST_CSR = 7;                               /* enable, interrupt, CPU clock */
}

uint32_t hal_time_ms(void)
{
    return ticks_ms;
}

/* ---- flash ---- */

static int in_writable_flash(uint32_t addr, uint32_t len)
{
    return addr >= META0_ADDR && addr <= FLASH_END && len <= FLASH_END - addr;
}

int hal_flash_erase(uint32_t addr, uint32_t len)
{
    volatile uint8_t *p = (volatile uint8_t *)addr;

    if (!in_writable_flash(addr, len) || addr % FLASH_SECTOR_SIZE || len % FLASH_SECTOR_SIZE)
        return -1;
    for (uint32_t i = 0; i < len; i++)
        p[i] = 0xFF;
    return 0;
}

int hal_flash_write(uint32_t addr, const void *src, uint32_t len)
{
    volatile uint8_t *p = (volatile uint8_t *)addr;
    const uint8_t *s = src;

    if (!in_writable_flash(addr, len))
        return -1;
    for (uint32_t i = 0; i < len; i++) {
        if ((p[i] & s[i]) != s[i])              /* would need a 0 -> 1 change */
            return -1;
    }
    for (uint32_t i = 0; i < len; i++)
        p[i] = s[i];
    return 0;
}

void hal_flash_read(uint32_t addr, void *dst, uint32_t len)
{
    const volatile uint8_t *p = (const volatile uint8_t *)addr;
    uint8_t *d = dst;

    for (uint32_t i = 0; i < len; i++)
        d[i] = p[i];
}

/* ---- UART ---- */

void hal_uart_init(void)
{
    UART0_BAUDDIV = SYSCLK_HZ / 115200u;
    UART0_CTRL = UART_CTRL_TXEN | UART_CTRL_RXEN;
}

void hal_uart_putc(uint8_t c)
{
    while (UART0_STATE & UART_STATE_TXFULL)
        ;
    UART0_DATA = c;
}

int hal_uart_getc(uint8_t *c, uint32_t timeout_ms)
{
    uint32_t start = ticks_ms;

    for (;;) {
        if (UART0_STATE & UART_STATE_RXFULL) {
            *c = (uint8_t)UART0_DATA;
            return 0;
        }
        if (ticks_ms - start >= timeout_ms)
            return -1;
    }
}

/* ---- watchdog ---- */

void hal_wdt_start(uint32_t timeout_ms)
{
    /* Reset happens on the second expiry, so each period is half the timeout. */
    WDOG_LOCK = WDOG_UNLOCK_KEY;
    WDOG_LOAD = (timeout_ms / 2u) * (SYSCLK_HZ / 1000u);
    WDOG_CTRL = WDOG_CTRL_INTEN | WDOG_CTRL_RESEN;
    WDOG_LOCK = 0;
}

void hal_wdt_feed(void)
{
    WDOG_LOCK = WDOG_UNLOCK_KEY;
    WDOG_INTCLR = 1;                            /* also reloads the counter */
    WDOG_LOCK = 0;
}

/* ---- reset ---- */

uint32_t hal_reset_cause(void)
{
    /* The board has no reset-cause register. If the marker still says an
     * application was running, nobody asked for this reset: the watchdog
     * did it. */
    uint32_t marker = SHARED->run_marker;

    SHARED->run_marker = SHARED_RUN_NONE;
    if (marker == SHARED_RUN_APP)
        return HAL_RESET_WDT;
    if (marker == SHARED_RUN_SOFT)
        return HAL_RESET_SOFT;
    return HAL_RESET_POWER_ON;
}

void hal_system_reset(void)
{
    while (UART0_STATE & UART_STATE_TXFULL)     /* let the last log byte out */
        ;
    SHARED->run_marker = SHARED_RUN_SOFT;
    SCB_AIRCR = AIRCR_SYSRESETREQ;
    for (;;)
        ;
}

__attribute__((naked, noreturn)) static void branch_to(uint32_t sp, uint32_t pc)
{
    (void)sp;
    (void)pc;
    __asm__("msr msp, r0\n"
            "cpsie i\n"
            "bx r1\n");
}

void hal_start_app(uint32_t vector_table)
{
    const uint32_t *vt = (const uint32_t *)vector_table;

    while (UART0_STATE & UART_STATE_TXFULL)
        ;
    __asm__("cpsid i");
    SYST_CSR = 0;                               /* the application sets up its own tick */
    SCB_ICSR = ICSR_PENDSTCLR;
    SCB_VTOR = vector_table;
    branch_to(vt[0], vt[1]);
}
