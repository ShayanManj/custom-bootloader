/* Register definitions for the ARM MPS2 AN385 (Cortex-M3) board. */
#ifndef MPS2_H
#define MPS2_H

#include <stdint.h>

#define SYSCLK_HZ         25000000u

#define REG32(addr)       (*(volatile uint32_t *)(addr))

/* CMSDK APB UART 0 */
#define UART0_BASE        0x40004000u
#define UART0_DATA        REG32(UART0_BASE + 0x00u)
#define UART0_STATE       REG32(UART0_BASE + 0x04u)
#define UART0_CTRL        REG32(UART0_BASE + 0x08u)
#define UART0_BAUDDIV     REG32(UART0_BASE + 0x10u)
#define UART_STATE_TXFULL (1u << 0)
#define UART_STATE_RXFULL (1u << 1)
#define UART_CTRL_TXEN    (1u << 0)
#define UART_CTRL_RXEN    (1u << 1)

/* CMSDK APB watchdog */
#define WDOG_BASE         0x40008000u
#define WDOG_LOAD         REG32(WDOG_BASE + 0x000u)
#define WDOG_VALUE        REG32(WDOG_BASE + 0x004u)
#define WDOG_CTRL         REG32(WDOG_BASE + 0x008u)
#define WDOG_INTCLR       REG32(WDOG_BASE + 0x00Cu)
#define WDOG_LOCK         REG32(WDOG_BASE + 0xC00u)
#define WDOG_CTRL_INTEN   (1u << 0)
#define WDOG_CTRL_RESEN   (1u << 1)
#define WDOG_UNLOCK_KEY   0x1ACCE551u

/* Cortex-M system control block and SysTick */
#define SCB_ICSR          REG32(0xE000ED04u)
#define SCB_VTOR          REG32(0xE000ED08u)
#define SCB_AIRCR         REG32(0xE000ED0Cu)
#define ICSR_PENDSTCLR    (1u << 25)
#define AIRCR_SYSRESETREQ 0x05FA0004u
#define SYST_CSR          REG32(0xE000E010u)
#define SYST_RVR          REG32(0xE000E014u)
#define SYST_CVR          REG32(0xE000E018u)

#endif
