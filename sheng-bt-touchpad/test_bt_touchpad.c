// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "bt_touchpad.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void set_finger(uint8_t report[BT_TOUCHPAD_REPORT_LEN], unsigned slot,
                       unsigned tip, unsigned confidence, unsigned id,
                       unsigned x, unsigned y)
{
    uint8_t *p = report + 2 + 5 * slot;
    p[0] = (uint8_t)((tip ? 1u : 0u) | (confidence ? 2u : 0u) |
                     ((id & 0x3fu) << 2));
    p[1] = (uint8_t)(x & 0xffu);
    p[2] = (uint8_t)((x >> 8) & 0xffu);
    p[3] = (uint8_t)(y & 0xffu);
    p[4] = (uint8_t)((y >> 8) & 0xffu);
}

static void decode_contact(const uint8_t c[9], int *raw_x, int *raw_y,
                           int *state, int *slot)
{
    int ux = c[0] | ((c[1] & 0x1fu) << 8);
    int uy = ((c[1] >> 5) & 0x07u) | (c[2] << 3) | ((c[3] & 0x03u) << 11);
    if (ux & 0x1000) ux -= 0x2000;
    if (uy & 0x1000) uy -= 0x2000;
    *raw_x = ux;
    *raw_y = uy;
    *state = (c[3] >> 5) & 0x07;
    *slot = c[8] & 0x0f;
}

static void contact_matches(const uint8_t c[9], int want_state, int want_slot,
                            int want_x, int want_y)
{
    int raw_x, raw_y, state, slot;
    decode_contact(c, &raw_x, &raw_y, &state, &slot);
    assert(state == want_state);
    assert(slot == want_slot);
    assert(raw_x == want_x);
    assert(raw_y == want_y);
}

static void test_initial_and_move(void)
{
    struct bt_touchpad_state state;
    struct bt_touchpad_batch batch;
    uint8_t report[BT_TOUCHPAD_REPORT_LEN];

    bt_touchpad_reset(&state);
    memset(report, 0, sizeof(report));
    report[0] = BT_TOUCHPAD_REPORT_ID;
    assert(bt_touchpad_report(&state, report, 1000, &batch) == 0);

    set_finger(report, 0, 1, 1, 3, 707, 350);
    assert(bt_touchpad_report(&state, report, 1016, &batch) == 1);
    assert(batch.length[0] == 13);
    assert(batch.data[0][0] == BT_MT_REPORT_ID);
    contact_matches(batch.data[0] + 4, BT_MT_MAKE_TOUCH, 1, 0, -925);

    report[1] = 0;
    set_finger(report, 0, 1, 1, 3, 707, 350);
    assert(bt_touchpad_report(&state, report, 1032, &batch) == 1);
    contact_matches(batch.data[0] + 4, BT_MT_TOUCHING, 1, 0, -925);
}

static void test_lift_and_empty_frame(void)
{
    struct bt_touchpad_state state;
    struct bt_touchpad_batch batch;
    uint8_t report[BT_TOUCHPAD_REPORT_LEN];

    bt_touchpad_reset(&state);
    memset(report, 0, sizeof(report));
    report[0] = BT_TOUCHPAD_REPORT_ID;
    set_finger(report, 0, 1, 1, 3, 707, 350);
    assert(bt_touchpad_report(&state, report, 1016, &batch) == 1);

    set_finger(report, 0, 0, 0, 0, 0, 0);
    assert(bt_touchpad_report(&state, report, 1032, &batch) == 2);
    assert(batch.length[0] == 13);
    contact_matches(batch.data[0] + 4, BT_MT_OUT_OF_RANGE, 1, 0, -925);
    assert(batch.length[1] == 4);
    assert(batch.data[1][0] == BT_MT_REPORT_ID);
}

static void test_two_fingers_and_one_lift(void)
{
    struct bt_touchpad_state state;
    struct bt_touchpad_batch batch;
    uint8_t report[BT_TOUCHPAD_REPORT_LEN];

    bt_touchpad_reset(&state);
    memset(report, 0, sizeof(report));
    report[0] = BT_TOUCHPAD_REPORT_ID;

    set_finger(report, 0, 1, 1, 1, 100, 100);
    set_finger(report, 1, 1, 1, 2, 1000, 600);
    assert(bt_touchpad_report(&state, report, 1016, &batch) == 1);
    assert(batch.length[0] == 22);
    contact_matches(batch.data[0] + 4, BT_MT_MAKE_TOUCH, 1, -2747, -2050);
    contact_matches(batch.data[0] + 13, BT_MT_MAKE_TOUCH, 2, 1326, 200);

    /* Lift finger 2 and move finger 1: the released slot and the remaining
     * contact go out in the same frame. */
    set_finger(report, 0, 1, 1, 1, 200, 100);
    set_finger(report, 1, 0, 0, 0, 0, 0);
    assert(bt_touchpad_report(&state, report, 1032, &batch) == 1);
    assert(batch.length[0] == 22);
    contact_matches(batch.data[0] + 4, BT_MT_OUT_OF_RANGE, 2, 1326, 200);
    contact_matches(batch.data[0] + 13, BT_MT_TOUCHING, 1, -2295, -2050);
}

static void test_buttons(void)
{
    struct bt_touchpad_state state;
    struct bt_touchpad_batch batch;
    uint8_t report[BT_TOUCHPAD_REPORT_LEN];

    bt_touchpad_reset(&state);
    memset(report, 0, sizeof(report));
    report[0] = BT_TOUCHPAD_REPORT_ID;
    report[1] = 1; /* left button */
    assert(bt_touchpad_report(&state, report, 1000, &batch) == 1);
    assert(batch.length[0] == 4);
    assert(batch.data[0][0] == BT_MT_REPORT_ID);
    assert((batch.data[0][1] & 1u) == 1u);

    report[1] = 0;
    assert(bt_touchpad_report(&state, report, 1016, &batch) == 1);
    assert(batch.length[0] == 4);
    assert((batch.data[0][1] & 1u) == 0u);
}

static void test_three_fingers(void)
{
    struct bt_touchpad_state state;
    struct bt_touchpad_batch batch;
    uint8_t report[BT_TOUCHPAD_REPORT_LEN];

    bt_touchpad_reset(&state);
    memset(report, 0, sizeof(report));
    report[0] = BT_TOUCHPAD_REPORT_ID;
    set_finger(report, 0, 1, 1, 0, 0, 0);
    set_finger(report, 1, 1, 1, 1, 707, 350);
    set_finger(report, 2, 1, 1, 2, 1414, 700);
    assert(bt_touchpad_report(&state, report, 1016, &batch) == 1);
    assert(batch.length[0] == 31);
    contact_matches(batch.data[0] + 4, BT_MT_MAKE_TOUCH, 1, -3200, -2500);
    contact_matches(batch.data[0] + 13, BT_MT_MAKE_TOUCH, 2, 0, -925);
    contact_matches(batch.data[0] + 22, BT_MT_MAKE_TOUCH, 3, 3200, 650);
}

static void test_gap_restarts_contact(void)
{
    struct bt_touchpad_state state;
    struct bt_touchpad_batch batch;
    uint8_t report[BT_TOUCHPAD_REPORT_LEN];

    bt_touchpad_reset(&state);
    memset(report, 0, sizeof(report));
    report[0] = BT_TOUCHPAD_REPORT_ID;
    set_finger(report, 0, 1, 1, 4, 100, 100);
    assert(bt_touchpad_report(&state, report, 1000, &batch) == 1);
    contact_matches(batch.data[0] + 4, BT_MT_MAKE_TOUCH, 1, -2747, -2050);

    /* Same contact ID but a long pause and a large jump: a new path. */
    set_finger(report, 0, 1, 1, 4, 1000, 600);
    assert(bt_touchpad_report(&state, report, 2000, &batch) == 1);
    assert(batch.length[0] == 22);
    contact_matches(batch.data[0] + 4, BT_MT_OUT_OF_RANGE, 1, -2747, -2050);
    contact_matches(batch.data[0] + 13, BT_MT_MAKE_TOUCH, 2, 1326, 200);
}

static void test_bad_report_and_clamp(void)
{
    struct bt_touchpad_state state;
    struct bt_touchpad_batch batch;
    uint8_t report[BT_TOUCHPAD_REPORT_LEN];

    bt_touchpad_reset(&state);
    memset(report, 0, sizeof(report));
    report[0] = 0;
    assert(bt_touchpad_report(&state, report, 1000, &batch) == 0);

    report[0] = BT_TOUCHPAD_REPORT_ID;
    set_finger(report, 0, 1, 1, 7, 65535, 65535);
    assert(bt_touchpad_report(&state, report, 1000, &batch) == 1);
    contact_matches(batch.data[0] + 4, BT_MT_MAKE_TOUCH, 1, 3200, 650);
}

int main(void)
{
    test_initial_and_move();
    test_lift_and_empty_frame();
    test_two_fingers_and_one_lift();
    test_buttons();
    test_three_fingers();
    test_gap_restarts_contact();
    test_bad_report_and_clamp();
    printf("bt_touchpad: all tests passed\n");
    return 0;
}
