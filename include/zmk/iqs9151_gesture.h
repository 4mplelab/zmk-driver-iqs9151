#pragma once

#include <zephyr/device.h>

#include <stdbool.h>
#include <stdint.h>

/* Range shared by the tap time, tap move, and tap-drag gap values. */
#define IQS9151_GESTURE_VALUE_MIN 1
#define IQS9151_GESTURE_VALUE_MAX 1000

/* Inertia decay: speed x value/1000 every 10 ms (higher glides longer). */
#define IQS9151_GESTURE_DECAY_MIN 500
#define IQS9151_GESTURE_DECAY_MAX 999
/* One-finger movement delay that drops the slide while lifting, in ms. */
#define IQS9151_GESTURE_LIFT_DELAY_MAX 60
/* Cursor speed across the narrow side relative to along it, in percent. */
#define IQS9151_GESTURE_NARROW_PERCENT_MIN 50
#define IQS9151_GESTURE_NARROW_PERCENT_MAX 300
/* Turning in one direction before one finger's circles start scrolling. */
#define IQS9151_GESTURE_CIRCLE_START_MIN 90
#define IQS9151_GESTURE_CIRCLE_START_MAX 1080
#define IQS9151_GESTURE_CIRCLE_ROUNDNESS_MAX 100
#define IQS9151_GESTURE_CIRCLE_MAX_MS_MAX 3000

/* What a two-finger pinch does (iqs9151_gesture_config.pinch_mode). */
#define IQS9151_PINCH_MODE_OFF 0
/* INPUT_BTN_7 held with REL_WHEEL, for a modifier mapped to BTN_7 in the keymap. */
#define IQS9151_PINCH_MODE_WHEEL 1
/* IQS9151_EDGE_KEY_PINCH held with the distance change, for the edge processor. */
#define IQS9151_PINCH_MODE_ACTION 2
/* Change in the fingers' distance, in coordinate units, that starts a pinch. */
#define IQS9151_GESTURE_PINCH_START_MIN 1
#define IQS9151_GESTURE_PINCH_START_MAX 2000

/*
 * One- and two-finger gesture parameters that can change at runtime.
 * Defaults come from the matching CONFIG_INPUT_IQS9151_1F_* / 2F_* options.
 *
 * The tapdrag flags keep the button pressed after a tap while waiting for a
 * second touch (CONFIG_INPUT_IQS9151_1F/2F_PRESSHOLD_ENABLE). As with Kconfig,
 * they still press the button when the matching tap flag is false, so clear
 * both flags to turn the tap off.
 *
 * Cursor inertia, two-finger scrolling, and scroll inertia default to
 * CONFIG_INPUT_IQS9151_CURSOR_INERTIA_*, SCROLL_X/Y_ENABLE, and
 * SCROLL_INERTIA_*. Turning scrolling off makes two fingers do nothing but
 * taps and pinch.
 */
struct iqs9151_gesture_config {
    bool one_finger_tap_enable;
    uint16_t one_finger_tap_max_ms;
    uint16_t one_finger_tap_move;
    bool one_finger_tapdrag_enable;
    uint16_t one_finger_tapdrag_gap_ms;
    bool two_finger_tap_enable;
    uint16_t two_finger_tap_max_ms;
    uint16_t two_finger_tap_move;
    bool two_finger_tapdrag_enable;
    bool cursor_inertia_enable;
    uint16_t cursor_inertia_decay;
    bool two_finger_scroll_enable;
    bool scroll_inertia_enable;
    uint16_t scroll_inertia_decay;
    /* 0..IQS9151_GESTURE_LIFT_DELAY_MAX; CONFIG_INPUT_IQS9151_LIFT_DELAY_MS. */
    uint16_t lift_delay_ms;
    /*
     * One-finger movement moves the cursor. When false, one finger only
     * moves through a recognized edge gesture (for example a scroll-only
     * pad); taps and two-finger gestures are unaffected.
     */
    bool pointer_enable;
    /*
     * Cursor movement across the pad's narrow side (X on a tall pad, Y on a
     * wide one) relative to the other axis, in percent
     * (CONFIG_INPUT_IQS9151_CURSOR_NARROW_PERCENT). The narrow side leaves
     * less room to move, so a higher value makes up for it. Edges are not
     * affected.
     */
    uint16_t cursor_narrow_percent;
    /*
     * Circular scrolling (CONFIG_INPUT_IQS9151_CIRCLE_SCROLL): once one
     * finger's path has turned circle_start_deg in one direction, the touch
     * stops moving the cursor and its turning goes to the circle action
     * (IQS9151_EDGE_KEY_CIRCLE). Before that the cursor moves as usual. The
     * path must also be round: circle_roundness is the least
     * 4 pi area / length^2 in percent (0 is no check), so a line traced back
     * and forth stays a cursor move. The turn must take at most
     * circle_max_ms (0 is no limit), so a slow curve of the cursor does not
     * start one either.
     */
    bool circle_enable;
    uint16_t circle_start_deg;
    uint8_t circle_roundness;
    uint16_t circle_max_ms;
    /*
     * IQS9151_PINCH_MODE_*. The default is WHEEL with
     * CONFIG_INPUT_IQS9151_2F_PINCH_ENABLE, ACTION with
     * CONFIG_INPUT_IQS9151_2F_PINCH_ACTION, else OFF. pinch_start is
     * CONFIG_INPUT_IQS9151_2F_PINCH_START_DISTANCE.
     */
    uint8_t pinch_mode;
    uint16_t pinch_start;
};

void iqs9151_gesture_config_default(struct iqs9151_gesture_config *config);
int iqs9151_gesture_config_get(const struct device *dev, struct iqs9151_gesture_config *config);
/*
 * Returns -EINVAL when a value is outside IQS9151_GESTURE_VALUE_MIN..MAX or a
 * decay outside IQS9151_GESTURE_DECAY_MIN..MAX, or a lift delay above
 * IQS9151_GESTURE_LIFT_DELAY_MAX.
 */
int iqs9151_gesture_config_set(const struct device *dev,
                               const struct iqs9151_gesture_config *config);
