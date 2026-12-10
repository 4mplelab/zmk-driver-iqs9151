#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * Movement along an edge, positive when sliding up (left/right edges) or
 * right (top/bottom edges). `rel_y` grows downward, so it is negated.
 */
static inline int32_t iqs9151_edge_along(bool vertical_edge, int32_t rel, bool reverse) {
    int32_t along = vertical_edge ? -rel : rel;
    return reverse ? -along : along;
}

/*
 * Add `along` to `accum` and return the whole steps of `amount` it now holds,
 * keeping the rest in `accum`. Positive steps are up/right.
 */
static inline int32_t iqs9151_edge_take_steps(int32_t *accum, int32_t along, uint16_t amount) {
    if (amount == 0U) {
        return 0;
    }
    *accum += along;
    const int32_t steps = *accum / (int32_t)amount;
    *accum -= steps * (int32_t)amount;
    return steps;
}
