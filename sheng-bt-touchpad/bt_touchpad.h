/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Bluetooth HID touchpad -> Apple MTCompactV7 translator.
 *
 * Input: the 17-byte input report 6 of a standard HID touchpad (VID 3151,
 *        PID 1020) on the sheng unit.  Layout, from the device's pre-parsed
 *        caps:
 *          byte 0      report ID (6)
 *          byte 1      buttons (bit0 = Button 1, bit1 = Button 2, bits 2..7 unused)
 *          for each of 3 fingers, 5 bytes:
 *            byte 0    bit0 Tip Switch, bit1 Confidence, bits2..7 Contact ID
 *            bytes 1-2 X (little endian, logical 0..1414)
 *            bytes 3-4 Y (little endian, logical 0..700)
 *        Physical surface: 12.80 cm x 6.30 cm (HID units 0x11, exponent -2).
 *
 * Output: MTCompactV7 frames (report 0x31) for a virtual Apple multitouch
 *         trackpad whose sensor surface descriptor is 12800 x 6300 (0.01 mm),
 *         minX -6400, maxX +6400, minY 0, maxY +6300.
 */
#ifndef BT_TOUCHPAD_H
#define BT_TOUCHPAD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BT_TOUCHPAD_REPORT_ID 0x06u
#define BT_TOUCHPAD_REPORT_LEN 17u
#define BT_TOUCHPAD_FINGERS 3u
#define BT_TOUCHPAD_SLOTS 15u
#define BT_TOUCHPAD_MAX_OUT 4u
#define BT_TOUCHPAD_MAX_FRAME 160u

/* Logical coordinate ranges of the HID report. */
#define BT_TOUCHPAD_X_MAX 1414u
#define BT_TOUCHPAD_Y_MAX 700u
/* Physical surface, in units of 0.01 mm (HID physical 12.80 cm x 6.30 cm). */
#define BT_TOUCHPAD_SURFACE_WIDTH 12800u
#define BT_TOUCHPAD_SURFACE_HEIGHT 6300u

/* MTCompactV7 report ID and contact types. */
#define BT_MT_REPORT_ID 0x31u
#define BT_MT_MAKE_TOUCH 3u
#define BT_MT_TOUCHING 4u
#define BT_MT_OUT_OF_RANGE 7u

struct bt_touchpad_finger {
    uint8_t contact_id;
    uint16_t x;
    uint16_t y;
};

struct bt_touchpad_slot {
    uint8_t active;
    uint8_t contact_id;
    uint16_t x;
    uint16_t y;
};

struct bt_touchpad_state {
    struct bt_touchpad_slot slots[BT_TOUCHPAD_SLOTS];
    uint8_t fingers_down;
    uint8_t buttons;
    uint16_t retired_last;
    uint8_t ts_started;
    uint32_t last_ts21;
    uint32_t at_ms;
};

struct bt_touchpad_batch {
    uint8_t data[BT_TOUCHPAD_MAX_OUT][BT_TOUCHPAD_MAX_FRAME];
    uint16_t length[BT_TOUCHPAD_MAX_OUT];
    unsigned count;
};

void bt_touchpad_reset(struct bt_touchpad_state *state);

/* Returns the number of MTCompactV7 frames in out (0..BT_TOUCHPAD_MAX_OUT). */
unsigned bt_touchpad_report(struct bt_touchpad_state *state,
                            const uint8_t report[BT_TOUCHPAD_REPORT_LEN],
                            uint32_t now_ms,
                            struct bt_touchpad_batch *out);

#ifdef __cplusplus
}
#endif

#endif /* BT_TOUCHPAD_H */
