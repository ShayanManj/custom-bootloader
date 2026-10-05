/* A small area at the top of RAM that neither linker script uses and that
 * startup code does not clear, so its contents survive a reset. It carries
 * requests from the application to the bootloader and boot information the
 * other way. Only the bootloader ever writes flash metadata. */
#ifndef SHARED_H
#define SHARED_H

#include <stdint.h>
#include "core/layout.h"

#define SHARED_MAGIC       0x53484152u

/* request: application -> bootloader, consumed on the next boot */
#define SHARED_REQ_NONE    0u
#define SHARED_REQ_CONFIRM 0xC0F1C0F1u   /* the running trial image is good */
#define SHARED_REQ_STAY    0x57A157A1u   /* stay in update mode */

/* run_marker: tells a watchdog reset from an intentional one */
#define SHARED_RUN_NONE    0u
#define SHARED_RUN_APP     0xA9900001u   /* set by the bootloader before the jump */
#define SHARED_RUN_SOFT    0x50F70001u   /* set just before a software reset */

typedef struct {
    uint32_t magic;
    uint32_t request;
    uint32_t run_marker;
    uint32_t boot_slot;         /* bootloader -> application */
    uint32_t boot_slot_state;
    uint32_t boot_version;
} shared_t;

#define SHARED ((volatile shared_t *)SHARED_ADDR)

#endif
