#include <stddef.h>
#include <stdlib.h>
#include "test.h"
#include "fixtures.h"
#include "core/meta.h"
#include "hal/host/hal_host.h"

static meta_t sample(void)
{
    meta_t m;
    memset(&m, 0, sizeof m);
    m.slot_state[0] = SLOT_CONFIRMED;
    m.slot_state[1] = SLOT_TRIAL;
    m.trial_attempts_left = 2;
    m.active_slot = 1;
    m.last_boot_status = ST_OK_TRIAL;
    return m;
}

static bool same_fields(const meta_t *a, const meta_t *b)
{
    return a->slot_state[0] == b->slot_state[0] && a->slot_state[1] == b->slot_state[1] &&
           a->trial_attempts_left == b->trial_attempts_left &&
           a->active_slot == b->active_slot && a->last_boot_status == b->last_boot_status;
}

TEST(blank_flash_has_no_metadata)
{
    meta_t m;
    host_flash_reset(0xFF);
    CHECK(!meta_load(&m));
    host_flash_reset(0x00);
    CHECK(!meta_load(&m));
}

TEST(random_flash_has_no_metadata)
{
    meta_t m;
    host_flash_reset(0xFF);
    srand(1234);
    for (uint32_t i = 0; i < 2 * FLASH_SECTOR_SIZE; i++)
        *host_flash_ptr(META0_ADDR + i) = (uint8_t)rand();
    CHECK(!meta_load(&m));
}

TEST(stored_record_loads_back)
{
    meta_t m = sample(), r;
    host_flash_reset(0xFF);
    CHECK_EQ(meta_store(&m), ST_OK);
    CHECK(meta_load(&r));
    CHECK(same_fields(&m, &r));
    CHECK_EQ(r.seq, 1);
}

TEST(first_store_works_on_zeroed_flash)
{
    meta_t m = sample(), r;
    host_flash_reset(0x00);
    CHECK_EQ(meta_store(&m), ST_OK);
    CHECK(meta_load(&r));
    CHECK(same_fields(&m, &r));
}

TEST(stores_alternate_between_copies)
{
    meta_t m = sample(), c0, c1, r;
    host_flash_reset(0xFF);
    meta_store(&m);
    meta_store(&m);
    meta_store(&m);
    memcpy(&c0, host_flash_ptr(META0_ADDR), sizeof c0);
    memcpy(&c1, host_flash_ptr(META1_ADDR), sizeof c1);
    CHECK_EQ(c0.seq, 3);
    CHECK_EQ(c1.seq, 2);
    CHECK(meta_load(&r));
    CHECK_EQ(r.seq, 3);
}

TEST(corrupt_newest_copy_falls_back_to_older)
{
    meta_t m = sample(), r;
    host_flash_reset(0xFF);
    meta_store(&m);                     /* seq 1, copy 0 */
    m.active_slot = 0;
    meta_store(&m);                     /* seq 2, copy 1 */
    host_flash_ptr(META1_ADDR)[9] ^= 0x01;
    CHECK(meta_load(&r));
    CHECK_EQ(r.seq, 1);
    CHECK_EQ(r.active_slot, 1);
}

TEST(record_with_out_of_range_fields_is_rejected)
{
    meta_t m = sample(), r;
    host_flash_reset(0xFF);
    m.magic = META_MAGIC;
    m.seq = 5;
    m.slot_state[0] = 9;
    m.crc = crc32_update(0, &m, offsetof(meta_t, crc));
    hal_flash_write(META0_ADDR, &m, sizeof m);
    CHECK(!meta_load(&r));
}

/* Simulates a power cut at every flash operation of a metadata update.
 * Whatever happens, the next boot must find either the old or the new
 * record, complete. */
TEST(power_cut_during_store_never_loses_metadata)
{
    static uint8_t snapshot[2 * FLASH_SECTOR_SIZE];
    meta_t base = sample(), next, r;
    int ops;

    host_flash_reset(0xFF);
    meta_store(&base);
    meta_store(&base);

    for (int round = 0; round < 2; round++) {   /* cover writes to either copy */
        memcpy(snapshot, host_flash_ptr(META0_ADDR), sizeof snapshot);
        ops = host_flash_op_count();
        next = base;
        next.slot_state[1] = SLOT_BAD;
        next.active_slot = 0;
        next.last_boot_status = ST_ROLLED_BACK;
        CHECK_EQ(meta_store(&next), ST_OK);
        ops = host_flash_op_count() - ops;
        CHECK(ops >= 2);

        for (int k = 0; k < ops; k++) {
            meta_t attempt = base;
            attempt.slot_state[1] = SLOT_BAD;
            attempt.active_slot = 0;
            attempt.last_boot_status = ST_ROLLED_BACK;
            memcpy(host_flash_ptr(META0_ADDR), snapshot, sizeof snapshot);
            host_flash_fail_after(k);
            CHECK(meta_store(&attempt) != ST_OK);
            host_flash_fail_after(-1);
            CHECK(meta_load(&r));
            CHECK(same_fields(&r, &base));
            CHECK_EQ(r.seq, base.seq);
        }

        memcpy(host_flash_ptr(META0_ADDR), snapshot, sizeof snapshot);
        meta_store(&base);
    }
}

TEST(store_reports_flash_failures)
{
    meta_t m = sample();
    host_flash_reset(0xFF);
    host_flash_fail_after(0);
    CHECK_EQ(meta_store(&m), ST_FLASH_ERASE_FAILED);
    host_flash_reset(0xFF);
    host_flash_fail_after(1);
    CHECK_EQ(meta_store(&m), ST_FLASH_WRITE_FAILED);
}

TEST(rebuild_marks_valid_slots_confirmed)
{
    meta_t m;
    host_flash_reset(0xFF);
    fx_install_image(0, 500, IMAGE_VERSION(1, 0, 0));
    meta_rebuild(&m);
    CHECK_EQ(m.slot_state[0], SLOT_CONFIRMED);
    CHECK_EQ(m.slot_state[1], SLOT_EMPTY);
    CHECK_EQ(m.active_slot, 0);

    fx_install_image(1, 500, IMAGE_VERSION(1, 1, 0));
    meta_rebuild(&m);
    CHECK_EQ(m.slot_state[0], SLOT_CONFIRMED);
    CHECK_EQ(m.slot_state[1], SLOT_CONFIRMED);
    CHECK_EQ(m.active_slot, 1);
}

TEST(rebuild_of_blank_device_has_no_images)
{
    meta_t m;
    host_flash_reset(0x00);
    meta_rebuild(&m);
    CHECK_EQ(m.slot_state[0], SLOT_EMPTY);
    CHECK_EQ(m.slot_state[1], SLOT_EMPTY);
    CHECK_EQ(m.active_slot, 0);
}

TEST_MAIN()
