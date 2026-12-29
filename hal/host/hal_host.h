/* Host HAL backend for unit tests: flash is an array, the UART is a pair
 * of buffers, and time only moves when a test or a UART timeout moves it. */
#ifndef HAL_HOST_H
#define HAL_HOST_H

#include <stdint.h>

/* Fills all of flash with a byte and clears fault injection and counters. */
void     host_flash_reset(uint8_t fill);
uint8_t *host_flash_ptr(uint32_t addr);
/* The next `ops` erase/write calls succeed; the one after that does half
 * of its work and fails, and every later call fails without effect (the
 * power is gone). A negative value disables fault injection. */
void     host_flash_fail_after(int ops);
/* Number of erase/write calls that changed flash since the last reset. */
int      host_flash_op_count(void);

/* Empties both UART directions and clears gaps and per-byte time. */
void     host_uart_reset(void);
void     host_uart_feed(const uint8_t *data, uint32_t len);
/* The sender pauses for `ms` before the next byte that is fed. */
void     host_uart_feed_gap(uint32_t ms);
/* Receiving a byte takes this long (default 0: bytes arrive instantly). */
void     host_uart_set_byte_ms(uint32_t ms);
uint32_t host_uart_take(uint8_t *out, uint32_t max);
void     host_time_advance(uint32_t ms);
int      host_wdt_feeds(void);
void     host_set_reset_cause(uint32_t cause);

#endif
