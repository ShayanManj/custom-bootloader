/* Platform probe: checks the three properties of the QEMU machine that the
 * bootloader design depends on.
 *   W   - the code region is writable by the guest
 *   P   - its contents persist across a system reset
 *   WDT - the watchdog resets the machine
 */
#include <stdint.h>
#include "hal/mps2/mps2.h"

#define STAGE       REG32(0x203FFF00u)
#define STAGE_1     0x50524F01u
#define STAGE_2     0x50524F02u
#define TEST_WORD   REG32(0x00010000u)
#define TEST_VALUE  0xC0FFEE01u

static void put(const char *s)
{
    while (*s) {
        while (UART0_STATE & UART_STATE_TXFULL)
            ;
        UART0_DATA = (uint8_t)*s++;
    }
    while (UART0_STATE & UART_STATE_TXFULL)
        ;
}

int main(void)
{
    UART0_BAUDDIV = SYSCLK_HZ / 115200u;
    UART0_CTRL = UART_CTRL_TXEN;

    if (STAGE == STAGE_1) {
        put(TEST_WORD == TEST_VALUE ? "P=OK\r\n" : "P=FAIL\r\n");
        STAGE = STAGE_2;
        WDOG_LOCK = WDOG_UNLOCK_KEY;
        WDOG_LOAD = SYSCLK_HZ / 2u;
        WDOG_CTRL = WDOG_CTRL_INTEN | WDOG_CTRL_RESEN;
        for (;;)
            ;
    }
    if (STAGE == STAGE_2) {
        STAGE = 0;
        put("WDT=OK\r\nDONE\r\n");
        for (;;)
            ;
    }

    TEST_WORD = TEST_VALUE;
    put(TEST_WORD == TEST_VALUE ? "W=OK\r\n" : "W=FAIL\r\n");
    STAGE = STAGE_1;
    SCB_AIRCR = AIRCR_SYSRESETREQ;
    for (;;)
        ;
}
