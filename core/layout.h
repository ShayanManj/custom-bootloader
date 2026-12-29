/* Memory map. Shared by the bootloader, the application, and the tests. */
#ifndef LAYOUT_H
#define LAYOUT_H

#include <stdint.h>

#define FLASH_SECTOR_SIZE 0x1000u

#define BOOT_BASE   0x00000000u
#define BOOT_SIZE   0x00008000u
#define META0_ADDR  0x00008000u
#define META1_ADDR  0x00009000u
#define SLOT_A_BASE 0x00010000u
#define SLOT_B_BASE 0x00050000u
#define SLOT_SIZE   0x00040000u
#define SLOT_COUNT  2
#define FLASH_END   (SLOT_B_BASE + SLOT_SIZE)

#define RAM_BASE    0x20000000u
#define RAM_SIZE    0x00400000u
/* Top of RAM, excluded from both linker scripts, not cleared on reset. */
#define SHARED_ADDR (RAM_BASE + RAM_SIZE - 0x100u)

static inline uint32_t slot_base(int slot)
{
    return slot == 0 ? SLOT_A_BASE : SLOT_B_BASE;
}

#endif
