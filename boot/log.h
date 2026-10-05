/* Text output on the UART. */
#ifndef LOG_H
#define LOG_H

#include <stdint.h>

void log_str(const char *s);
void log_dec(uint32_t v);
void log_version(uint32_t version);     /* MAJOR.MINOR.PATCH */

#endif
