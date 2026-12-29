#include "boot/log.h"
#include "hal/hal.h"

void log_str(const char *s)
{
    while (*s)
        hal_uart_putc((uint8_t)*s++);
}

void log_dec(uint32_t v)
{
    char buf[10];
    int n = 0;

    do {
        buf[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v);
    while (n)
        hal_uart_putc((uint8_t)buf[--n]);
}

void log_version(uint32_t version)
{
    log_dec(version >> 24);
    log_str(".");
    log_dec((version >> 16) & 0xFFu);
    log_str(".");
    log_dec(version & 0xFFFFu);
}
