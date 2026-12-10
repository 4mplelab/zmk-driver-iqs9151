#pragma once

/*
 * Key codes the IQS9151 driver reports while a one-finger edge gesture is
 * active: pressed when the slide along the edge is recognized, released when
 * the finger lifts. Movement during the gesture is still reported as
 * REL_X/REL_Y. The values match Linux BTN_TRIGGER_HAPPY1..4, which ZMK's
 * input listener ignores.
 */
#define IQS9151_EDGE_KEY_LEFT 0x2c0
#define IQS9151_EDGE_KEY_RIGHT 0x2c1
#define IQS9151_EDGE_KEY_TOP 0x2c2
#define IQS9151_EDGE_KEY_BOTTOM 0x2c3

/*
 * Pressed and released once when a touch that starts on a swipe edge has
 * moved inward by the swipe distance (BTN_TRIGGER_HAPPY5..8).
 */
#define IQS9151_EDGE_KEY_SWIPE_LEFT 0x2c4
#define IQS9151_EDGE_KEY_SWIPE_RIGHT 0x2c5
#define IQS9151_EDGE_KEY_SWIPE_TOP 0x2c6
#define IQS9151_EDGE_KEY_SWIPE_BOTTOM 0x2c7

/*
 * Held while one finger draws circles (CONFIG_INPUT_IQS9151_CIRCLE_SCROLL,
 * BTN_TRIGGER_HAPPY9). Meanwhile the turning is reported as REL_Y in degrees,
 * positive clockwise, and the cursor does not move; the edge processor runs
 * the action of IQS9151_EDGE_ZONE_CIRCLE as for a slide down a side edge.
 */
#define IQS9151_EDGE_KEY_CIRCLE 0x2c8

/*
 * Held during a two-finger pinch when the gesture config's pinch_mode is
 * IQS9151_PINCH_MODE_ACTION (BTN_TRIGGER_HAPPY10). Meanwhile the change in the
 * fingers' distance is reported as REL_Y, negative while spreading; the edge
 * processor runs the action of IQS9151_EDGE_ZONE_PINCH as for a slide along a
 * side edge: spreading is up (the first binding).
 */
#define IQS9151_EDGE_KEY_PINCH 0x2c9

/* Edge zones, as used by the zmk,input-processor-iqs9151-edge children. */
#define IQS9151_EDGE_ZONE_LEFT 0
#define IQS9151_EDGE_ZONE_RIGHT 1
#define IQS9151_EDGE_ZONE_TOP 2
#define IQS9151_EDGE_ZONE_BOTTOM 3
/* Not an edge: the action of circular scrolling. */
#define IQS9151_EDGE_ZONE_CIRCLE 4
/* Not an edge: the action of a two-finger pinch. */
#define IQS9151_EDGE_ZONE_PINCH 5

/*
 * What a slide along an edge does. Scrolls emit one wheel step per `amount`
 * of movement; STEP invokes a binding per `amount`; ONCE invokes one binding
 * per touch. The first binding is for sliding up or right, the second for
 * down or left.
 */
#define IQS9151_EDGE_ACTION_NONE 0
#define IQS9151_EDGE_ACTION_SCROLL_V 1
#define IQS9151_EDGE_ACTION_SCROLL_H 2
#define IQS9151_EDGE_ACTION_STEP 3
#define IQS9151_EDGE_ACTION_ONCE 4
