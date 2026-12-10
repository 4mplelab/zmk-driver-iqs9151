#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <zmk/behavior.h>

/*
 * Runtime actions of the zmk,input-processor-iqs9151-edge processors, by split
 * source (0 is the central, N is peripheral N; the processor's `source`) and
 * edge (IQS9151_EDGE_ZONE_* in <dt-bindings/zmk/iqs9151_edge.h>, including
 * IQS9151_EDGE_ZONE_CIRCLE for circular scrolling and IQS9151_EDGE_ZONE_PINCH
 * for a two-finger pinch). Defaults come from the
 * processors' devicetree children.
 */
struct iqs9151_edge_action {
    uint8_t type;    /* IQS9151_EDGE_ACTION_* */
    uint16_t amount; /* Movement per scroll or STEP step; unused by ONCE. */
    bool reverse;
    /* SCROLL_V/H: keep scrolling and slow down after the finger lifts. */
    bool inertia;
    /* [0]: slide up or right, [1]: slide down or left. behavior_dev may be NULL. */
    struct zmk_behavior_binding bindings[2];
    /* Runs once when a touch swipes inward from the edge. behavior_dev may be NULL. */
    struct zmk_behavior_binding swipe;
};

uint8_t iqs9151_edge_action_source_count(void);
int iqs9151_edge_action_get(uint8_t source, uint8_t edge, struct iqs9151_edge_action *action);
/* The devicetree default, unaffected by iqs9151_edge_action_set(). */
int iqs9151_edge_action_get_default(uint8_t source, uint8_t edge,
                                    struct iqs9151_edge_action *action);
/* Returns -EINVAL for an unknown source, edge or type, or a zero amount. */
int iqs9151_edge_action_set(uint8_t source, uint8_t edge, const struct iqs9151_edge_action *action);

/*
 * How fast edge scroll inertia slows down, shared by all edges: the speed is
 * multiplied by per_mille / 1000 every 10 ms, so higher values glide longer.
 * The default is CONFIG_INPUT_IQS9151_SCROLL_INERTIA_DECAY (or 980).
 */
#define IQS9151_EDGE_INERTIA_DECAY_MIN 500
#define IQS9151_EDGE_INERTIA_DECAY_MAX 999
uint16_t iqs9151_edge_inertia_decay_get(void);
/* Returns -EINVAL outside IQS9151_EDGE_INERTIA_DECAY_MIN..MAX. */
int iqs9151_edge_inertia_decay_set(uint16_t per_mille);
