#include "test.h"
#include "fixtures.h"
#include "core/slot.h"
#include "hal/host/hal_host.h"

#define V1 IMAGE_VERSION(1, 0, 0)
#define V2 IMAGE_VERSION(1, 1, 0)

static meta_t m;
static boot_choice_t c;
static bool dirty;

/* Installs images (version 0 = leave blank) and sets slot states. */
static void device(uint32_t ver_a, int state_a, uint32_t ver_b, int state_b)
{
    host_flash_reset(0xFF);
    if (ver_a)
        fx_install_image(0, 600, ver_a);
    if (ver_b)
        fx_install_image(1, 600, ver_b);
    memset(&m, 0, sizeof m);
    m.slot_state[0] = (uint8_t)state_a;
    m.slot_state[1] = (uint8_t)state_b;
    dirty = false;
}

static bool select_slot(void)
{
    dirty = false;
    memset(&c, 0xEE, sizeof c);
    return slot_select(&m, &c, &dirty);
}

TEST(confirmed_image_boots_without_metadata_change)
{
    device(V1, SLOT_CONFIRMED, 0, SLOT_EMPTY);
    CHECK(select_slot());
    CHECK_EQ(c.slot, 0);
    CHECK_EQ(c.status, ST_OK);
    CHECK_EQ(c.hdr.version, V1);
    CHECK(!dirty);
}

TEST(new_image_boots_on_trial)
{
    device(V1, SLOT_CONFIRMED, V2, SLOT_NEW);
    CHECK(select_slot());
    CHECK_EQ(c.slot, 1);
    CHECK_EQ(c.status, ST_OK_TRIAL);
    CHECK_EQ(m.slot_state[1], SLOT_TRIAL);
    CHECK_EQ(m.trial_attempts_left, 2);
    CHECK(dirty);
}

TEST(unconfirmed_image_is_rolled_back_after_three_boots)
{
    device(V1, SLOT_CONFIRMED, V2, SLOT_NEW);
    for (int left = 2; left >= 0; left--) {
        CHECK(select_slot());
        CHECK_EQ(c.slot, 1);
        CHECK_EQ(c.status, ST_OK_TRIAL);
        CHECK_EQ(m.trial_attempts_left, left);
    }
    CHECK(select_slot());
    CHECK_EQ(c.slot, 0);
    CHECK_EQ(c.status, ST_ROLLED_BACK);
    CHECK_EQ(c.hdr.version, V1);
    CHECK_EQ(m.slot_state[1], SLOT_BAD);
    CHECK_EQ(m.slot_state[0], SLOT_CONFIRMED);
    CHECK(dirty);
    CHECK_EQ(image_validate_slot(0, NULL), ST_OK);

    CHECK(select_slot());               /* later boots are ordinary */
    CHECK_EQ(c.slot, 0);
    CHECK_EQ(c.status, ST_OK);
    CHECK(!dirty);
}

/* The rejected image is made unbootable in flash too. Otherwise, if the
 * metadata were ever lost and rebuilt from the slot contents, it would
 * come back as a good image. */
TEST(rolled_back_image_does_not_survive_metadata_loss)
{
    meta_t rebuilt;
    device(V1, SLOT_CONFIRMED, V2, SLOT_NEW);
    for (int i = 0; i < 4; i++)
        select_slot();
    CHECK_EQ(c.status, ST_ROLLED_BACK);
    CHECK(image_validate_slot(1, NULL) != ST_OK);
    meta_rebuild(&rebuilt);
    CHECK_EQ(rebuilt.slot_state[0], SLOT_CONFIRMED);
    CHECK_EQ(rebuilt.slot_state[1], SLOT_EMPTY);
    CHECK_EQ(rebuilt.active_slot, 0);
}

/* Checked before a host is allowed to start an update: the update must
 * not be sent to the slot holding the only image that still works. */
TEST(damaged_confirmed_image_is_found_before_an_update_starts)
{
    device(V1, SLOT_CONFIRMED, V2, SLOT_CONFIRMED);
    m.active_slot = 1;
    CHECK_EQ(slot_update_target(&m), 0);
    host_flash_ptr(SLOT_B_BASE + IMAGE_APP_OFFSET + 300)[0] ^= 0x01;
    slot_check_confirmed(&m, &dirty);
    CHECK(dirty);
    CHECK_EQ(m.slot_state[1], SLOT_BAD);
    CHECK_EQ(m.slot_state[0], SLOT_CONFIRMED);
    CHECK_EQ(slot_update_target(&m), 1);

    dirty = false;
    slot_check_confirmed(&m, &dirty);
    CHECK(!dirty);
}

TEST(active_confirmed_image_boots_again)
{
    device(V1, SLOT_CONFIRMED, V2, SLOT_CONFIRMED);
    m.active_slot = 1;
    CHECK(select_slot());
    CHECK_EQ(c.slot, 1);
    CHECK(!dirty);
}

/* After a forced downgrade the older version is the active one, and it
 * must stay active across resets. */
TEST(active_image_wins_even_if_other_slot_is_newer)
{
    device(V1, SLOT_CONFIRMED, V2, SLOT_CONFIRMED);
    m.active_slot = 0;
    CHECK(select_slot());
    CHECK_EQ(c.slot, 0);
    CHECK_EQ(c.hdr.version, V1);
}

TEST(newest_confirmed_image_boots_when_active_slot_is_unusable)
{
    device(V1, SLOT_BAD, V2, SLOT_CONFIRMED);
    m.active_slot = 0;
    CHECK(select_slot());
    CHECK_EQ(c.slot, 1);
}

TEST(corrupt_confirmed_image_is_marked_bad_and_skipped)
{
    device(V2, SLOT_CONFIRMED, V1, SLOT_CONFIRMED);
    host_flash_ptr(SLOT_A_BASE + IMAGE_APP_OFFSET + 200)[0] ^= 0x01;
    CHECK(select_slot());
    CHECK_EQ(c.slot, 1);
    CHECK_EQ(c.status, ST_OK);
    CHECK_EQ(m.slot_state[0], SLOT_BAD);
    CHECK(dirty);
}

TEST(corrupt_new_image_is_marked_bad_and_old_one_boots)
{
    device(V2, SLOT_NEW, V1, SLOT_CONFIRMED);
    host_flash_ptr(SLOT_A_BASE + IMAGE_APP_OFFSET + 200)[0] ^= 0x01;
    CHECK(select_slot());
    CHECK_EQ(c.slot, 1);
    CHECK_EQ(c.status, ST_OK);
    CHECK_EQ(m.slot_state[0], SLOT_BAD);
}

TEST(empty_device_has_nothing_to_boot)
{
    device(0, SLOT_EMPTY, 0, SLOT_EMPTY);
    CHECK(!select_slot());
    CHECK_EQ(c.status, ST_NO_VALID_IMAGE);
    CHECK(!dirty);
}

TEST(bad_and_empty_slots_are_never_booted_even_if_image_is_valid)
{
    device(V1, SLOT_BAD, V2, SLOT_EMPTY);
    CHECK(!select_slot());
    CHECK_EQ(c.status, ST_NO_VALID_IMAGE);
}

TEST(exhausted_trial_with_no_fallback_leaves_nothing_to_boot)
{
    device(V1, SLOT_TRIAL, 0, SLOT_EMPTY);
    m.trial_attempts_left = 0;
    CHECK(!select_slot());
    CHECK_EQ(c.status, ST_NO_VALID_IMAGE);
    CHECK_EQ(m.slot_state[0], SLOT_BAD);
    CHECK(dirty);
}

TEST(update_goes_to_the_slot_that_is_not_the_best_confirmed_one)
{
    device(V1, SLOT_CONFIRMED, 0, SLOT_EMPTY);
    CHECK_EQ(slot_update_target(&m), 1);
    device(0, SLOT_EMPTY, V1, SLOT_CONFIRMED);
    CHECK_EQ(slot_update_target(&m), 0);
    device(V1, SLOT_CONFIRMED, V2, SLOT_CONFIRMED);
    m.active_slot = 1;
    CHECK_EQ(slot_update_target(&m), 0);
    device(V1, SLOT_CONFIRMED, V2, SLOT_CONFIRMED);
    m.active_slot = 0;                  /* running the older one after a downgrade */
    CHECK_EQ(slot_update_target(&m), 1);
    device(0, SLOT_EMPTY, 0, SLOT_EMPTY);
    CHECK_EQ(slot_update_target(&m), 0);
    device(V1, SLOT_TRIAL, 0, SLOT_EMPTY);
    CHECK_EQ(slot_update_target(&m), 1);
    device(V1, SLOT_CONFIRMED, V2, SLOT_TRIAL);
    CHECK_EQ(slot_update_target(&m), 1);
}

TEST(confirmed_version_is_that_of_the_image_in_use)
{
    uint32_t v = 0;
    device(V1, SLOT_CONFIRMED, V2, SLOT_TRIAL);
    m.active_slot = 1;
    CHECK(slot_confirmed_version(&m, &v));
    CHECK_EQ(v, V1);
    device(V1, SLOT_CONFIRMED, V2, SLOT_CONFIRMED);
    m.active_slot = 1;
    CHECK(slot_confirmed_version(&m, &v));
    CHECK_EQ(v, V2);
    m.active_slot = 0;
    CHECK(slot_confirmed_version(&m, &v));
    CHECK_EQ(v, V1);
    device(V1, SLOT_NEW, 0, SLOT_EMPTY);
    CHECK(!slot_confirmed_version(&m, &v));
}

TEST(confirm_promotes_trial_slot_only)
{
    device(V1, SLOT_CONFIRMED, V2, SLOT_TRIAL);
    m.active_slot = 1;
    m.trial_attempts_left = 2;
    slot_confirm_active(&m, &dirty);
    CHECK_EQ(m.slot_state[1], SLOT_CONFIRMED);
    CHECK_EQ(m.trial_attempts_left, 0);
    CHECK(dirty);

    dirty = false;
    slot_confirm_active(&m, &dirty);
    CHECK(!dirty);

    device(V1, SLOT_BAD, V2, SLOT_CONFIRMED);
    m.active_slot = 0;
    slot_confirm_active(&m, &dirty);
    CHECK_EQ(m.slot_state[0], SLOT_BAD);
    CHECK(!dirty);
}

TEST_MAIN()
