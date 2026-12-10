#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Declared, not included, so host unit tests can use the zone structs. */
struct device;

/* Zones in this order: left, right, top, bottom. */
#define IQS9151_EDGE_ZONE_COUNT 4

#define IQS9151_EDGE_WIDTH_MIN 1
#define IQS9151_EDGE_WIDTH_MAX 50
#define IQS9151_EDGE_START_MOVE_MIN 1
#define IQS9151_EDGE_START_MOVE_MAX 4095
#define IQS9151_EDGE_SWIPE_DISTANCE_MIN 1
#define IQS9151_EDGE_SWIPE_DISTANCE_MAX 4095

/*
 * One edge zone. `width_percent` reaches inward from the edge, relative to the
 * pad's width (left/right) or height (top/bottom). `from_percent` and
 * `to_percent` limit where along the edge a touch may start: top to bottom for
 * the left and right edges, left to right for the top and bottom edges.
 */
struct iqs9151_edge_zone {
    /* Slides along the edge start gestures. */
    bool enabled;
    /*
     * Moving inward sends the swipe key once the touch has moved
     * `swipe_distance`; the cursor never starts from this edge.
     */
    bool swipe;
    uint8_t width_percent;
    uint8_t from_percent;
    uint8_t to_percent;
};

struct iqs9151_edge_config {
    struct iqs9151_edge_zone zones[IQS9151_EDGE_ZONE_COUNT];
    /*
     * Slide along the edge, in coordinate units, before the gesture starts:
     * along Y for the left and right edges (sides), along X for the top and
     * bottom edges (ends). The axes have different units per millimetre, so
     * they are set separately. Moving across an edge by the other axis's
     * amount first makes the touch a normal pointer move.
     */
    uint16_t start_move_sides;
    uint16_t start_move_ends;
    /* Inward movement, in coordinate units, that makes a swipe. */
    uint16_t swipe_distance;
};

/* Defaults come from CONFIG_INPUT_IQS9151_EDGE_*. */
void iqs9151_edge_config_default(struct iqs9151_edge_config *config);
int iqs9151_edge_config_get(const struct device *dev, struct iqs9151_edge_config *config);
/* Returns -EINVAL for an out-of-range value or from_percent >= to_percent. */
int iqs9151_edge_config_set(const struct device *dev, const struct iqs9151_edge_config *config);

/* Electrode columns (Rx) and rows (Tx) in scan order, to draw the pad. */
int iqs9151_pad_size_get(const struct device *dev, uint8_t *rx_count, uint8_t *tx_count);
