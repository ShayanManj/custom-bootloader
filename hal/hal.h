/* Hardware abstraction layer. Everything in core/ reaches hardware only
 * through these functions; each target provides one implementation.
 *
 * Flash rules, enforced by every backend:
 *   - erase works on whole 4 KB sectors and sets every byte to 0xFF
 *   - a write can only clear bits; a write that would need to set a bit
 *     fails and leaves flash unchanged
 *   - the bootloader's own region cannot be erased or written
 * Flash functions return 0 on success and a negative value on failure.
 */
#ifndef HAL_H
#define HAL_H

#include <stdint.h>

enum { HAL_RESET_POWER_ON = 0, HAL_RESET_SOFT, HAL_RESET_WDT };

void     hal_init(void);

int      hal_flash_erase(uint32_t addr, uint32_t len);
int      hal_flash_write(uint32_t addr, const void *src, uint32_t len);
void     hal_flash_read(uint32_t addr, void *dst, uint32_t len);

void     hal_uart_init(void);
void     hal_uart_putc(uint8_t c);
/* Returns 0 and stores a byte, or a negative value after timeout_ms. */
int      hal_uart_getc(uint8_t *c, uint32_t timeout_ms);

void     hal_wdt_start(uint32_t timeout_ms);
void     hal_wdt_feed(void);

/* Why the system last reset (HAL_RESET_*). Meant for the bootloader, which
 * calls it once per boot. */
uint32_t hal_reset_cause(void);
void     hal_system_reset(void);
uint32_t hal_time_ms(void);

/* Hands control to an application: stops the HAL's own interrupt sources,
 * points the CPU at the application's vector table, loads its stack pointer
 * and jumps to its reset handler. Does not return on a real target. */
void     hal_start_app(uint32_t vector_table);

#endif
