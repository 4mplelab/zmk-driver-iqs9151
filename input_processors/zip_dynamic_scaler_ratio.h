#pragma once

#include <stdint.h>

/*
 * Scale `value` by new_lead / old_lead, rounded to the nearest x10 step and
 * clamped to [min, max]. Used so the split half cursor groups keep their
 * speed relative to ZDS_XY when a key steps all of them.
 */
static inline uint16_t zip_dynamic_scaler_follow(uint16_t old_lead, uint16_t new_lead,
                                                 uint16_t value, uint16_t min, uint16_t max) {
    uint32_t next = old_lead == 0U
                        ? new_lead
                        : ((uint32_t)value * new_lead + old_lead / 2U) / old_lead;

    if (next < min) {
        return min;
    }
    if (next > max) {
        return max;
    }
    return (uint16_t)next;
}
