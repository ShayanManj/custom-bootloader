#include <string.h>
#include "core/layout.h"
#include "hal/hal.h"
#include "hal/host/hal_host.h"

static uint8_t flash[FLASH_END];
static int fail_after = -1;      /* successful ops left before the fault; -1 = off */
static int power_lost;
static int op_count;

static uint8_t uart_rx[8192];
static uint32_t uart_rx_head, uart_rx_tail;
static uint8_t uart_tx[8192];
static uint32_t uart_tx_len;
static struct { uint32_t pos, ms; } uart_gap[8];
static int uart_gaps;
static uint32_t uart_byte_ms;

static uint32_t now_ms;
static int wdt_feeds;
static uint32_t reset_cause;

void host_flash_reset(uint8_t fill)
{
    memset(flash, fill, sizeof flash);
    fail_after = -1;
    power_lost = 0;
    op_count = 0;
}

uint8_t *host_flash_ptr(uint32_t addr)
{
    return &flash[addr];
}

void host_flash_fail_after(int ops)
{
    fail_after = ops;
    power_lost = 0;
}

int host_flash_op_count(void)
{
    return op_count;
}

static int writable(uint32_t addr, uint32_t len)
{
    return addr >= META0_ADDR && addr <= FLASH_END && len <= FLASH_END - addr;
}

/* Returns 1 if this operation is the one hit by the injected fault. */
static int fault_now(void)
{
    if (fail_after < 0)
        return 0;
    if (fail_after == 0) {
        power_lost = 1;
        return 1;
    }
    fail_after--;
    return 0;
}

int hal_flash_erase(uint32_t addr, uint32_t len)
{
    if (!writable(addr, len) || addr % FLASH_SECTOR_SIZE || len % FLASH_SECTOR_SIZE)
        return -1;
    if (power_lost)
        return -1;
    if (fault_now()) {
        memset(&flash[addr], 0xFF, len / 2);
        return -1;
    }
    memset(&flash[addr], 0xFF, len);
    op_count++;
    return 0;
}

int hal_flash_write(uint32_t addr, const void *src, uint32_t len)
{
    const uint8_t *p = src;

    if (!writable(addr, len))
        return -1;
    for (uint32_t i = 0; i < len; i++) {
        if ((flash[addr + i] & p[i]) != p[i])
            return -1;
    }
    if (power_lost)
        return -1;
    if (fault_now()) {
        memcpy(&flash[addr], p, len / 2);
        return -1;
    }
    memcpy(&flash[addr], p, len);
    op_count++;
    return 0;
}

void hal_flash_read(uint32_t addr, void *dst, uint32_t len)
{
    memcpy(dst, &flash[addr], len);
}

void host_uart_reset(void)
{
    uart_rx_head = uart_rx_tail = 0;
    uart_tx_len = 0;
    uart_gaps = 0;
    uart_byte_ms = 0;
}

void host_uart_feed_gap(uint32_t ms)
{
    uart_gap[uart_gaps].pos = uart_rx_tail;
    uart_gap[uart_gaps].ms = ms;
    uart_gaps++;
}

void host_uart_set_byte_ms(uint32_t ms)
{
    uart_byte_ms = ms;
}

void host_uart_feed(const uint8_t *data, uint32_t len)
{
    memcpy(&uart_rx[uart_rx_tail], data, len);
    uart_rx_tail += len;
}

uint32_t host_uart_take(uint8_t *out, uint32_t max)
{
    uint32_t n = uart_tx_len < max ? uart_tx_len : max;
    memcpy(out, uart_tx, n);
    uart_tx_len = 0;
    return n;
}

void host_time_advance(uint32_t ms)
{
    now_ms += ms;
}

int host_wdt_feeds(void)
{
    return wdt_feeds;
}

void host_set_reset_cause(uint32_t cause)
{
    reset_cause = cause;
}

void hal_init(void)
{
}

void hal_uart_init(void)
{
}

void hal_uart_putc(uint8_t c)
{
    if (uart_tx_len < sizeof uart_tx)
        uart_tx[uart_tx_len++] = c;
}

int hal_uart_getc(uint8_t *c, uint32_t timeout_ms)
{
    if (uart_rx_head == uart_rx_tail) {
        now_ms += timeout_ms;
        return -1;
    }
    for (int i = 0; i < uart_gaps; i++) {
        if (uart_gap[i].pos != uart_rx_head || uart_gap[i].ms == 0)
            continue;
        if (uart_gap[i].ms > timeout_ms) {      /* still pausing */
            uart_gap[i].ms -= timeout_ms;
            now_ms += timeout_ms;
            return -1;
        }
        now_ms += uart_gap[i].ms;
        uart_gap[i].ms = 0;
    }
    now_ms += uart_byte_ms;
    *c = uart_rx[uart_rx_head++];
    return 0;
}

void hal_wdt_start(uint32_t timeout_ms)
{
    (void)timeout_ms;
}

void hal_wdt_feed(void)
{
    wdt_feeds++;
}

uint32_t hal_reset_cause(void)
{
    return reset_cause;
}

void hal_system_reset(void)
{
}

uint32_t hal_time_ms(void)
{
    return now_ms;
}

void hal_start_app(uint32_t vector_table)
{
    (void)vector_table;
}
