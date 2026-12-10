#ifndef ZEPHYR_DRIVERS_INPUT_IQS9151_CIRCLE_H_
#define ZEPHYR_DRIVERS_INPUT_IQS9151_CIRCLE_H_

#include <stdbool.h>
#include <stdint.h>

/*
 * Circular scrolling: one finger drawing circles. The heading of the finger's
 * path is sampled every `step` of movement, so sensor jitter does not count
 * as turning. Once the heading has turned `start` in one direction (the
 * largest rise or fall of the summed turning, so a small wobble back does
 * not restart the count), the touch is a circle and further turning is
 * reported. Angles are in tenths of a degree; Y grows downward, so positive
 * is clockwise on the pad.
 *
 * Turning alone also counts a line traced back and forth, whose two
 * turnarounds add up to 360 degrees. So the path since the turning began must
 * also be round enough: 4 pi area / length^2 is 1 for a circle, about 0.45
 * for a 5:1 ellipse, and near 0 for a line traced back and forth.
 */

/* The path up to a sample, from where the turning in one direction began. */
struct iqs9151_circle_mark {
    int32_t x;
    int32_t y;
    int64_t area2;
    uint32_t length;
    uint32_t ms;
};

struct iqs9151_circle {
    bool anchored;
    bool headed;
    bool active;
    uint16_t anchor_x;
    uint16_t anchor_y;
    int16_t heading;
    int32_t sum;
    int32_t low;
    int32_t high;
    /* Twice the signed area swept around the first sample, and the length. */
    int64_t area2;
    uint32_t length;
    uint16_t origin_x;
    uint16_t origin_y;
    uint32_t now_ms;
    struct iqs9151_circle_mark at_low;
    struct iqs9151_circle_mark at_high;
};

static inline void iqs9151_circle_reset(struct iqs9151_circle *circle) {
    *circle = (struct iqs9151_circle){0};
}

/* atan2(y, x) in tenths of a degree, -1800..1800, within about 0.3 degrees. */
static inline int32_t iqs9151_atan2_d10(int32_t y, int32_t x) {
    const int32_t ax = x < 0 ? -x : x;
    const int32_t ay = y < 0 ? -y : y;

    if (ax == 0 && ay == 0) {
        return 0;
    }

    /* atan(z) ~ 45z + 15.64z(1 - z) degrees for 0 <= z <= 1, z in 1/1024. */
    const bool steep = ay > ax;
    const int32_t z = steep ? (ax * 1024) / ay : (ay * 1024) / ax;
    int32_t angle = (450 * z + (156 * z * (1024 - z)) / 1024) / 1024;

    if (steep) {
        angle = 900 - angle;
    }
    if (x < 0) {
        angle = 1800 - angle;
    }
    return y < 0 ? -angle : angle;
}

static inline uint32_t iqs9151_isqrt(uint32_t v) {
    uint32_t root = 0U;

    for (uint32_t bit = 1UL << 30; bit != 0U; bit >>= 2) {
        if (v >= root + bit) {
            v -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
    }
    return root;
}

static inline struct iqs9151_circle_mark iqs9151_circle_mark(const struct iqs9151_circle *circle) {
    return (struct iqs9151_circle_mark){
        .x = (int32_t)circle->anchor_x - (int32_t)circle->origin_x,
        .y = (int32_t)circle->anchor_y - (int32_t)circle->origin_y,
        .area2 = circle->area2,
        .length = circle->length,
        .ms = circle->now_ms,
    };
}

/*
 * Whether the path from `from` to the current sample, closed with a straight
 * line, has a roundness of at least `percent`.
 */
static inline bool iqs9151_circle_round(const struct iqs9151_circle *circle,
                                        const struct iqs9151_circle_mark *from, uint8_t percent) {
    const struct iqs9151_circle_mark now = iqs9151_circle_mark(circle);
    const int64_t area2 =
        now.area2 - from->area2 + (int64_t)now.x * from->y - (int64_t)from->x * now.y;
    const int32_t cx = from->x - now.x;
    const int32_t cy = from->y - now.y;
    const uint64_t length =
        (uint64_t)(now.length - from->length) + iqs9151_isqrt((uint32_t)(cx * cx + cy * cy));

    /* 4 pi A / L^2 >= percent / 100, with A = area2 / 2; 628 is 200 pi. */
    return 628ULL * (uint64_t)(area2 < 0 ? -area2 : area2) >= (uint64_t)percent * length * length;
}

/*
 * Feeds one finger position. Returns the turning since the last sample while
 * the touch is a circle (0 before that), and sets *started on the sample
 * that makes it one: `start` turning in one direction along a path with a
 * roundness of at least `roundness` percent (0 turns the check off), within
 * `max_ms` (0 is no limit). A turn that takes longer counts again from where
 * it is, so a slow curve of the cursor is no circle but a quick circle drawn
 * after it still is.
 */
static inline int32_t iqs9151_circle_update(struct iqs9151_circle *circle, uint16_t x, uint16_t y,
                                            uint16_t step, int32_t start, uint8_t roundness,
                                            uint32_t now_ms, uint16_t max_ms, bool *started) {
    *started = false;
    circle->now_ms = now_ms;
    if (!circle->anchored) {
        circle->anchored = true;
        circle->anchor_x = x;
        circle->anchor_y = y;
        circle->origin_x = x;
        circle->origin_y = y;
        return 0;
    }

    const int32_t dx = (int32_t)x - (int32_t)circle->anchor_x;
    const int32_t dy = (int32_t)y - (int32_t)circle->anchor_y;

    if (dx * dx + dy * dy < (int32_t)step * (int32_t)step) {
        return 0;
    }
    if (!circle->active) {
        const int32_t px = (int32_t)circle->anchor_x - (int32_t)circle->origin_x;
        const int32_t py = (int32_t)circle->anchor_y - (int32_t)circle->origin_y;

        circle->area2 += (int64_t)px * (py + dy) - (int64_t)(px + dx) * py;
        circle->length += iqs9151_isqrt((uint32_t)(dx * dx + dy * dy));
    }
    circle->anchor_x = x;
    circle->anchor_y = y;

    const int32_t heading = iqs9151_atan2_d10(dy, dx);

    if (!circle->headed) {
        circle->headed = true;
        circle->heading = (int16_t)heading;
        circle->at_low = iqs9151_circle_mark(circle);
        circle->at_high = circle->at_low;
        return 0;
    }

    int32_t delta = heading - circle->heading;

    circle->heading = (int16_t)heading;
    if (delta > 1800) {
        delta -= 3600;
    } else if (delta <= -1800) {
        delta += 3600;
    }
    if (circle->active) {
        return delta;
    }

    circle->sum += delta;
    if (max_ms != 0U) {
        if (now_ms - circle->at_low.ms > max_ms) {
            circle->low = circle->sum;
            circle->at_low = iqs9151_circle_mark(circle);
        }
        if (now_ms - circle->at_high.ms > max_ms) {
            circle->high = circle->sum;
            circle->at_high = iqs9151_circle_mark(circle);
        }
    }
    if ((circle->sum - circle->low >= start &&
         iqs9151_circle_round(circle, &circle->at_low, roundness)) ||
        (circle->high - circle->sum >= start &&
         iqs9151_circle_round(circle, &circle->at_high, roundness))) {
        circle->active = true;
        *started = true;
        return 0;
    }
    if (circle->sum < circle->low) {
        circle->low = circle->sum;
        circle->at_low = iqs9151_circle_mark(circle);
    }
    if (circle->sum > circle->high) {
        circle->high = circle->sum;
        circle->at_high = iqs9151_circle_mark(circle);
    }
    return 0;
}

#endif /* ZEPHYR_DRIVERS_INPUT_IQS9151_CIRCLE_H_ */
