// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * Bluetooth HID touchpad -> Apple MTCompactV7 translator (host-testable).
 * See bt_touchpad.h for the report layout this consumes.
 */
#include "bt_touchpad.h"

#include <string.h>

/* A pointer that pauses longer than this and then jumps is a new contact. */
#define BT_TOUCHPAD_GAP_MS 60u
#define BT_TOUCHPAD_JUMP_COUNTS 200

static uint32_t bt_next_ts21(struct bt_touchpad_state *state, uint32_t target_ms)
{
    if (!state->ts_started) {
        state->ts_started = 1;
        state->last_ts21 = target_ms;
    } else if ((int32_t)(target_ms - state->last_ts21) <= 0) {
        state->last_ts21 += 1u;
    } else {
        state->last_ts21 = target_ms;
    }
    return state->last_ts21 & 0x1fffffu;
}

static void bt_pack_header(uint8_t out[4], uint8_t button, uint32_t ts21)
{
    const uint32_t hdr = ((uint32_t)(button & 1u)) | ((ts21 & 0x1fffffu) << 3);
    out[0] = BT_MT_REPORT_ID;
    out[1] = (uint8_t)(hdr & 0xffu);
    out[2] = (uint8_t)((hdr >> 8) & 0xffu);
    out[3] = (uint8_t)((hdr >> 16) & 0xffu);
}

static void bt_pack_contact(uint8_t c[9], uint16_t x, uint16_t y,
                            uint8_t cstate, uint8_t pressure, uint8_t slot_id)
{
    if (x > BT_TOUCHPAD_X_MAX) x = (uint16_t)BT_TOUCHPAD_X_MAX;
    if (y > BT_TOUCHPAD_Y_MAX) y = (uint16_t)BT_TOUCHPAD_Y_MAX;

    /* x: raw 0..1414 -> surface -6400..+6400 (0.01 mm).  MT x = raw_x * 2. */
    const int32_t raw_x =
        (int32_t)(((uint32_t)x * (BT_TOUCHPAD_SURFACE_WIDTH / 2u) +
                   (BT_TOUCHPAD_X_MAX / 2u)) / BT_TOUCHPAD_X_MAX) -
        (int32_t)(BT_TOUCHPAD_SURFACE_WIDTH / 4u);
    /* y: raw 0..700 -> surface 0..6300 (0.01 mm).  MT y = raw_y * 2 + 5000.
     * This panel reports Y with the opposite sign from the MT surface
     * convention, so mirror it; otherwise a single-finger drag runs vertically
     * backwards on screen.  (350 is the midpoint, so it still maps to -925.) */
    const int32_t raw_y =
        ((int32_t)(BT_TOUCHPAD_Y_MAX - y) *
             (int32_t)(BT_TOUCHPAD_SURFACE_HEIGHT / BT_TOUCHPAD_Y_MAX) - 5000) / 2;

    const uint32_t ux = (uint32_t)raw_x & 0x1fffu;
    const uint32_t uy = (uint32_t)raw_y & 0x1fffu;

    c[0] = (uint8_t)(ux & 0xffu);
    c[1] = (uint8_t)(((ux >> 8) & 0x1fu) | ((uy & 0x07u) << 5));
    c[2] = (uint8_t)((uy >> 3) & 0xffu);
    c[3] = (uint8_t)(((uy >> 11) & 0x03u) | (2u << 2) |
                     (((uint32_t)cstate & 0x07u) << 5));
    if (cstate == BT_MT_OUT_OF_RANGE) {
        c[4] = 0;
        c[5] = 0;
        c[6] = 0;
        c[7] = 0;
    } else {
        c[4] = 100u;
        c[5] = 100u;
        c[6] = 30u;
        c[7] = pressure;
    }
    /* Bits 5..7 are the angle; 4 means none.  Bit 4 stays clear. */
    c[8] = (uint8_t)((slot_id & 0x0fu) | (4u << 5));
}

static void bt_add_finger(struct bt_touchpad_finger list[BT_TOUCHPAD_FINGERS],
                          uint8_t *count, uint8_t id, uint16_t x, uint16_t y)
{
    for (uint8_t i = 0; i < *count; ++i) {
        if (list[i].contact_id == id) {
            list[i].x = x;
            list[i].y = y;
            return;
        }
    }
    if (*count < BT_TOUCHPAD_FINGERS) {
        list[*count].contact_id = id;
        list[*count].x = x;
        list[*count].y = y;
        ++(*count);
    }
}

static void bt_commit_frame(struct bt_touchpad_state *state,
                            const struct bt_touchpad_finger *fingers, uint8_t nfingers,
                            uint8_t raw_buttons, uint32_t frame_ms,
                            struct bt_touchpad_batch *out)
{
    const uint8_t button = (raw_buttons & 1u) ? 1u : 0u;
    const int had_fingers = state->fingers_down != 0;
    const int paused = had_fingers && (frame_ms - state->at_ms > BT_TOUCHPAD_GAP_MS);
    state->at_ms = frame_ms;

    uint8_t matched_slot[BT_TOUCHPAD_SLOTS] = {0};
    uint8_t retired_slot[BT_TOUCHPAD_SLOTS] = {0};
    int finger_slot[BT_TOUCHPAD_FINGERS];
    for (uint8_t i = 0; i < nfingers; ++i) finger_slot[i] = -1;

    for (uint8_t i = 0; i < nfingers; ++i) {
        for (unsigned s = 0; s < BT_TOUCHPAD_SLOTS; ++s) {
            if (!state->slots[s].active || matched_slot[s] || retired_slot[s]) continue;
            if (state->slots[s].contact_id != fingers[i].contact_id) continue;
            const int32_t dx = (int32_t)fingers[i].x - (int32_t)state->slots[s].x;
            const int32_t dy = (int32_t)fingers[i].y - (int32_t)state->slots[s].y;
            const int32_t dist = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
            if (paused && dist > BT_TOUCHPAD_JUMP_COUNTS) {
                retired_slot[s] = 1;
            } else {
                matched_slot[s] = 1;
                finger_slot[i] = (int)s;
            }
            break;
        }
    }
    for (unsigned s = 0; s < BT_TOUCHPAD_SLOTS; ++s) {
        if (state->slots[s].active && !matched_slot[s]) retired_slot[s] = 1;
    }

    uint16_t used_mask = 0;
    for (unsigned s = 0; s < BT_TOUCHPAD_SLOTS; ++s) {
        if (matched_slot[s] || retired_slot[s]) used_mask |= (uint16_t)(1u << s);
    }

    if (out->count >= BT_TOUCHPAD_MAX_OUT) return;
    uint8_t *frame = out->data[out->count];
    unsigned nrecords = 0;
    int had_retired = 0;

    for (unsigned s = 0; s < BT_TOUCHPAD_SLOTS; ++s) {
        if (!retired_slot[s]) continue;
        bt_pack_contact(frame + 4 + 9 * nrecords, state->slots[s].x, state->slots[s].y,
                        BT_MT_OUT_OF_RANGE, 0u, (uint8_t)(s + 1u));
        ++nrecords;
        had_retired = 1;
        state->slots[s].active = 0;
    }

    int primary_assigned = 0;
    for (uint8_t i = 0; i < nfingers; ++i) {
        int slot = finger_slot[i];
        uint8_t cstate = BT_MT_TOUCHING;
        if (slot < 0) {
            /* MultitouchSupport ends a path only after a frame without its
             * slot; a slot the last frame lifted waits one frame, unless no
             * other slot is free. */
            for (unsigned pass = 0; pass < 2 && slot < 0; ++pass) {
                const uint16_t avoid =
                    (uint16_t)(used_mask | (pass ? 0u : state->retired_last));
                for (unsigned s = 0; s < BT_TOUCHPAD_SLOTS; ++s) {
                    if (!(avoid & (uint16_t)(1u << s))) {
                        slot = (int)s;
                        used_mask |= (uint16_t)(1u << s);
                        break;
                    }
                }
            }
            if (slot < 0) continue;
            cstate = BT_MT_MAKE_TOUCH;
            state->slots[slot].active = 1;
            state->slots[slot].contact_id = fingers[i].contact_id;
        }
        state->slots[slot].x = fingers[i].x;
        state->slots[slot].y = fingers[i].y;
        const uint8_t pressure = (button && !primary_assigned) ? 100u : 10u;
        primary_assigned = 1;
        bt_pack_contact(frame + 4 + 9 * nrecords, fingers[i].x, fingers[i].y,
                        cstate, pressure, (uint8_t)(slot + 1));
        ++nrecords;
    }

    unsigned active_now = 0;
    for (unsigned s = 0; s < BT_TOUCHPAD_SLOTS; ++s) {
        if (state->slots[s].active) ++active_now;
    }
    state->fingers_down = (uint8_t)active_now;

    if (nrecords == 0 && button == state->buttons) return;
    state->buttons = button;

    uint16_t retired_mask = 0;
    for (unsigned s = 0; s < BT_TOUCHPAD_SLOTS; ++s) {
        if (retired_slot[s]) retired_mask |= (uint16_t)(1u << s);
    }
    state->retired_last = retired_mask;

    bt_pack_header(frame, button, bt_next_ts21(state, frame_ms));
    out->length[out->count] = (uint16_t)(4u + 9u * nrecords);
    ++out->count;

    if (had_retired && active_now == 0 && button == 0 &&
        out->count < BT_TOUCHPAD_MAX_OUT) {
        uint8_t *empty = out->data[out->count];
        bt_pack_header(empty, 0u, bt_next_ts21(state, state->last_ts21 + 1u));
        out->length[out->count] = 4u;
        ++out->count;
        state->retired_last = 0; /* the empty frame lacks every slot */
    }
}

void bt_touchpad_reset(struct bt_touchpad_state *state)
{
    if (state) memset(state, 0, sizeof(*state));
}

unsigned bt_touchpad_report(struct bt_touchpad_state *state,
                            const uint8_t report[BT_TOUCHPAD_REPORT_LEN],
                            uint32_t now_ms,
                            struct bt_touchpad_batch *out)
{
    if (!out) return 0;
    out->count = 0;
    if (!state || !report || report[0] != BT_TOUCHPAD_REPORT_ID) return 0;

    struct bt_touchpad_finger fingers[BT_TOUCHPAD_FINGERS];
    uint8_t nfingers = 0;
    for (unsigned i = 0; i < BT_TOUCHPAD_FINGERS; ++i) {
        const uint8_t *p = report + 2 + 5 * i;
        if (!(p[0] & 1u)) continue; /* Tip Switch */
        const uint8_t id = (uint8_t)((p[0] >> 2) & 0x3fu);
        const uint16_t x = (uint16_t)(p[1] | ((uint16_t)p[2] << 8));
        const uint16_t y = (uint16_t)(p[3] | ((uint16_t)p[4] << 8));
        bt_add_finger(fingers, &nfingers, id, x, y);
    }

    bt_commit_frame(state, fingers, nfingers, (uint8_t)(report[1] & 3u),
                    now_ms, out);
    return out->count;
}
