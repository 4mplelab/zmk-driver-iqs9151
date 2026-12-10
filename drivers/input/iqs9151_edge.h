#ifndef ZEPHYR_DRIVERS_INPUT_IQS9151_EDGE_H_
#define ZEPHYR_DRIVERS_INPUT_IQS9151_EDGE_H_

#include <stdbool.h>
#include <stdint.h>

#include <zmk/iqs9151_edge_config.h>

enum iqs9151_edge {
    IQS9151_EDGE_NONE,
    IQS9151_EDGE_LEFT,
    IQS9151_EDGE_RIGHT,
    IQS9151_EDGE_TOP,
    IQS9151_EDGE_BOTTOM,
};

/*
 * The coordinate range a finger actually reaches. Sensing fades near the
 * pad's outline, so the reachable range can be narrower than the reported
 * resolution, and not evenly on both sides. Edge zones are measured from
 * these bounds; positions outside them count as on the bound.
 */
struct iqs9151_edge_bounds {
    uint16_t min_x;
    uint16_t max_x;
    uint16_t min_y;
    uint16_t max_y;
};

/* Distances to the left, right, top, and bottom bounds, and each axis span. */
static inline bool iqs9151_edge_distances(uint16_t x, uint16_t y,
                                          const struct iqs9151_edge_bounds *bounds,
                                          uint32_t distances[4], uint32_t axes[4]) {
    if (bounds->max_x <= bounds->min_x || bounds->max_y <= bounds->min_y) {
        return false;
    }

    const uint32_t cx = x < bounds->min_x ? bounds->min_x : (x > bounds->max_x ? bounds->max_x : x);
    const uint32_t cy = y < bounds->min_y ? bounds->min_y : (y > bounds->max_y ? bounds->max_y : y);
    const uint32_t span_x = bounds->max_x - bounds->min_x;
    const uint32_t span_y = bounds->max_y - bounds->min_y;

    distances[0] = cx - bounds->min_x;
    distances[1] = bounds->max_x - cx;
    distances[2] = cy - bounds->min_y;
    distances[3] = bounds->max_y - cy;
    axes[0] = span_x;
    axes[1] = span_x;
    axes[2] = span_y;
    axes[3] = span_y;
    return true;
}

/*
 * Compare normalized distances so the narrow and long axes share one scale.
 * `side_width` is the left/right zone width relative to the pad's width and
 * `end_width` the top/bottom width relative to its height, in percent.
 */
static inline enum iqs9151_edge iqs9151_edge_at(uint16_t x, uint16_t y,
                                                 const struct iqs9151_edge_bounds *bounds,
                                                 uint8_t side_width, uint8_t end_width) {
    uint32_t distances[4];
    uint32_t axes[4];

    if (!iqs9151_edge_distances(x, y, bounds, distances, axes)) {
        return IQS9151_EDGE_NONE;
    }

    const uint32_t widths[] = { side_width, side_width, end_width, end_width };
    uint32_t closest_distance = 0U;
    uint32_t closest_axis = 1U;
    enum iqs9151_edge edge = IQS9151_EDGE_NONE;

    for (uint32_t i = 0U; i < 4U; ++i) {
        if (distances[i] * 100U <= widths[i] * axes[i] &&
            (edge == IQS9151_EDGE_NONE ||
             distances[i] * closest_axis < closest_distance * axes[i])) {
            closest_distance = distances[i];
            closest_axis = axes[i];
            edge = (enum iqs9151_edge)(i + 1U);
        }
    }
    return edge;
}

static inline const char *iqs9151_edge_name(enum iqs9151_edge edge) {
    switch (edge) {
    case IQS9151_EDGE_LEFT: return "left";
    case IQS9151_EDGE_RIGHT: return "right";
    case IQS9151_EDGE_TOP: return "top";
    case IQS9151_EDGE_BOTTOM: return "bottom";
    default: return "none";
    }
}

static inline bool iqs9151_edge_movement_matches(enum iqs9151_edge edge,
                                                  int32_t dx, int32_t dy,
                                                  uint16_t start_move) {
    const bool vertical = edge == IQS9151_EDGE_LEFT || edge == IQS9151_EDGE_RIGHT;
    const int32_t along = vertical ? dy : dx;
    const int32_t across = vertical ? dx : dy;
    const uint32_t abs_along = (uint32_t)(along < 0 ? -along : along);
    const uint32_t abs_across = (uint32_t)(across < 0 ? -across : across);

    return edge != IQS9151_EDGE_NONE && abs_along >= start_move &&
           abs_along > abs_across;
}

static inline bool iqs9151_edge_is_vertical(enum iqs9151_edge edge) {
    return edge == IQS9151_EDGE_LEFT || edge == IQS9151_EDGE_RIGHT;
}

/*
 * Like iqs9151_edge_at(), but each zone has its own width and on/off, and the
 * touch must start inside the zone's range along the edge.
 */
static inline enum iqs9151_edge iqs9151_edge_zone_at(uint16_t x, uint16_t y,
                                                      const struct iqs9151_edge_bounds *bounds,
                                                      const struct iqs9151_edge_config *config) {
    uint32_t distances[4];
    uint32_t axes[4];

    if (!iqs9151_edge_distances(x, y, bounds, distances, axes)) {
        return IQS9151_EDGE_NONE;
    }

    uint32_t closest_distance = 0U;
    uint32_t closest_axis = 1U;
    enum iqs9151_edge edge = IQS9151_EDGE_NONE;

    for (uint32_t i = 0U; i < IQS9151_EDGE_ZONE_COUNT; ++i) {
        const struct iqs9151_edge_zone *zone = &config->zones[i];
        const enum iqs9151_edge candidate = (enum iqs9151_edge)(i + 1U);
        /* Position along the edge, 0..100: top to bottom or left to right. */
        const uint32_t along = iqs9151_edge_is_vertical(candidate)
                                   ? distances[2] * 100U / axes[2]
                                   : distances[0] * 100U / axes[0];

        if (!(zone->enabled || zone->swipe) || along < zone->from_percent || along > zone->to_percent ||
            distances[i] * 100U > (uint32_t)zone->width_percent * axes[i]) {
            continue;
        }
        if (edge == IQS9151_EDGE_NONE ||
            distances[i] * closest_axis < closest_distance * axes[i]) {
            closest_distance = distances[i];
            closest_axis = axes[i];
            edge = candidate;
        }
    }
    return edge;
}

/* Movement away from the edge, toward the pad's middle. */
static inline int32_t iqs9151_edge_inward(enum iqs9151_edge edge, int32_t dx, int32_t dy) {
    switch (edge) {
    case IQS9151_EDGE_LEFT: return dx;
    case IQS9151_EDGE_RIGHT: return -dx;
    case IQS9151_EDGE_TOP: return dy;
    case IQS9151_EDGE_BOTTOM: return -dy;
    default: return 0;
    }
}

/* The touch moved across the edge first, so it is a normal pointer move. */
static inline bool iqs9151_edge_movement_rejects(enum iqs9151_edge edge, int32_t dx, int32_t dy,
                                                 uint16_t start_move) {
    const bool vertical = iqs9151_edge_is_vertical(edge);
    const int32_t along = vertical ? dy : dx;
    const int32_t across = vertical ? dx : dy;
    const uint32_t abs_along = (uint32_t)(along < 0 ? -along : along);
    const uint32_t abs_across = (uint32_t)(across < 0 ? -across : across);

    return abs_across >= start_move && abs_across >= abs_along;
}

#endif /* ZEPHYR_DRIVERS_INPUT_IQS9151_EDGE_H_ */
