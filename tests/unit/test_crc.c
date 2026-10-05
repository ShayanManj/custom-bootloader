#include <string.h>
#include "test.h"
#include "core/crc.h"
#include "core/layout.h"
#include "hal/hal.h"
#include "hal/host/hal_host.h"

TEST(crc32_matches_standard_check_value)
{
    CHECK_EQ(crc32_update(0, "123456789", 9), 0xCBF43926u);
}

TEST(crc32_of_nothing_is_zero)
{
    CHECK_EQ(crc32_update(0, "", 0), 0u);
}

TEST(crc32_can_be_computed_in_pieces)
{
    uint32_t crc = crc32_update(0, "12345", 5);
    CHECK_EQ(crc32_update(crc, "6789", 4), 0xCBF43926u);
}

TEST(crc16_matches_standard_check_value)
{
    CHECK_EQ(crc16_ccitt("123456789", 9), 0x29B1u);
}

TEST(crc32_flash_matches_crc32_of_same_bytes)
{
    uint8_t buf[300];
    for (unsigned i = 0; i < sizeof buf; i++)
        buf[i] = (uint8_t)(i * 7 + 3);
    host_flash_reset(0xFF);
    CHECK_EQ(hal_flash_write(SLOT_A_BASE + 5, buf, sizeof buf), 0);
    CHECK_EQ(crc32_flash(SLOT_A_BASE + 5, sizeof buf), crc32_update(0, buf, sizeof buf));
}

TEST_MAIN()
