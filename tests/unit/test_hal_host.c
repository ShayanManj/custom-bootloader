#include <string.h>
#include "test.h"
#include "core/layout.h"
#include "hal/hal.h"
#include "hal/host/hal_host.h"

TEST(erase_sets_sector_to_ff)
{
    host_flash_reset(0x00);
    CHECK_EQ(hal_flash_erase(SLOT_A_BASE, FLASH_SECTOR_SIZE), 0);
    for (uint32_t i = 0; i < FLASH_SECTOR_SIZE; i++)
        CHECK_EQ(*host_flash_ptr(SLOT_A_BASE + i), 0xFF);
    CHECK_EQ(*host_flash_ptr(SLOT_A_BASE + FLASH_SECTOR_SIZE), 0x00);
}

TEST(erase_rejects_unaligned_range)
{
    host_flash_reset(0x00);
    CHECK(hal_flash_erase(SLOT_A_BASE + 4, FLASH_SECTOR_SIZE) < 0);
    CHECK(hal_flash_erase(SLOT_A_BASE, 100) < 0);
    CHECK_EQ(*host_flash_ptr(SLOT_A_BASE), 0x00);
}

TEST(write_can_only_clear_bits)
{
    uint8_t b;
    host_flash_reset(0xFF);
    b = 0x0F;
    CHECK_EQ(hal_flash_write(SLOT_A_BASE, &b, 1), 0);
    b = 0xF0;
    CHECK(hal_flash_write(SLOT_A_BASE, &b, 1) < 0);
    CHECK_EQ(*host_flash_ptr(SLOT_A_BASE), 0x0F);
    b = 0x0E;
    CHECK_EQ(hal_flash_write(SLOT_A_BASE, &b, 1), 0);
    CHECK_EQ(*host_flash_ptr(SLOT_A_BASE), 0x0E);
}

TEST(failed_write_changes_nothing)
{
    uint8_t buf[4] = { 0x00, 0x00, 0xFF, 0x00 };
    host_flash_reset(0xFF);
    *host_flash_ptr(SLOT_A_BASE + 2) = 0x7F;      /* third byte not erased */
    CHECK(hal_flash_write(SLOT_A_BASE, buf, 4) < 0);
    CHECK_EQ(*host_flash_ptr(SLOT_A_BASE), 0xFF);
}

TEST(bootloader_region_is_protected)
{
    uint8_t b = 0;
    host_flash_reset(0xFF);
    CHECK(hal_flash_erase(BOOT_BASE, FLASH_SECTOR_SIZE) < 0);
    CHECK(hal_flash_write(META0_ADDR - 1, &b, 1) < 0);
    CHECK(hal_flash_write(FLASH_END, &b, 1) < 0);
    CHECK(hal_flash_write(FLASH_END - 1, &b, 2) < 0);
    CHECK(hal_flash_erase(FLASH_END - FLASH_SECTOR_SIZE, 2 * FLASH_SECTOR_SIZE) < 0);
    CHECK(hal_flash_write(0xFFFFFFF0u, &b, 0x20) < 0);
    CHECK_EQ(hal_flash_write(META0_ADDR, &b, 1), 0);
}

TEST(injected_fault_stops_write_halfway_then_blocks_everything)
{
    uint8_t buf[8] = { 0 };
    host_flash_reset(0xFF);
    host_flash_fail_after(1);
    CHECK_EQ(hal_flash_write(SLOT_A_BASE, buf, 8), 0);
    CHECK(hal_flash_write(SLOT_A_BASE + 16, buf, 8) < 0);
    CHECK_EQ(*host_flash_ptr(SLOT_A_BASE + 16 + 3), 0x00);
    CHECK_EQ(*host_flash_ptr(SLOT_A_BASE + 16 + 4), 0xFF);
    CHECK(hal_flash_write(SLOT_A_BASE + 32, buf, 8) < 0);
    CHECK_EQ(*host_flash_ptr(SLOT_A_BASE + 32), 0xFF);
    CHECK_EQ(host_flash_op_count(), 1);
}

TEST(uart_timeout_advances_time)
{
    uint8_t c;
    uint32_t t0 = hal_time_ms();
    host_uart_feed((const uint8_t *)"x", 1);
    CHECK_EQ(hal_uart_getc(&c, 50), 0);
    CHECK_EQ(c, 'x');
    CHECK_EQ(hal_time_ms(), t0);
    CHECK(hal_uart_getc(&c, 50) < 0);
    CHECK_EQ(hal_time_ms(), t0 + 50);
}

TEST_MAIN()
