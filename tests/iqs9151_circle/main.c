#include "iqs9151_circle.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

/*
 * Feeds a path, a point every `ms` from `t0`, with a limit of `max_ms` to turn,
 * and returns the turning reported after the circle started.
 */
static int32_t draw_timed(struct iqs9151_circle *circle, const uint16_t (*points)[2], int count,
                          int32_t start, uint32_t t0, uint32_t ms, uint16_t max_ms,
                          int *started_at) {
    int32_t turned = 0;
    *started_at = -1;
    for (int i = 0; i < count; i++) {
        bool started;
        turned += iqs9151_circle_update(circle, points[i][0], points[i][1], 30U, start, 40U,
                                        t0 + (uint32_t)i * ms, max_ms, &started);
        if (started) {
            assert(*started_at < 0);
            *started_at = i;
        }
    }
    return turned;
}

/* Without a time limit. */
static int32_t draw(struct iqs9151_circle *circle, const uint16_t (*points)[2], int count,
                    int32_t start, int *started_at) {
    return draw_timed(circle, points, count, start, 0U, 10U, 0U, started_at);
}

/* An ellipse `height` times as tall as wide, with a little jitter. */
static int ellipse_path(uint16_t (*points)[2], double turns, double radius, double height,
                        double direction) {
    const int count = (int)(turns * 180.0);
    for (int i = 0; i <= count; i++) {
        const double a = direction * i * M_PI / 90.0;
        points[i][0] = (uint16_t)lround(600.0 + radius * cos(a) + (i % 3) - 1);
        points[i][1] = (uint16_t)lround(1500.0 + height * radius * sin(a));
    }
    return count + 1;
}

static int circle_path(uint16_t (*points)[2], double turns, double radius, double direction) {
    return ellipse_path(points, turns, radius, 1.0, direction);
}

/*
 * Up and back down `times` times along x = 600, turning round through a
 * small arc of `bulge` at each end, always the same way round.
 */
static int back_and_forth(uint16_t (*points)[2], int times, double bulge) {
    int n = 0;
    for (int t = 0; t < times; t++) {
        const double side = (t % 2 == 0) ? 1.0 : -1.0;
        for (int i = 0; i <= 100; i++, n++) {
            const double y = (t % 2 == 0) ? 2000.0 - i * 10.0 : 1000.0 + i * 10.0;
            points[n][0] = (uint16_t)lround(600.0 + side * bulge * sin(i * M_PI / 100.0));
            points[n][1] = (uint16_t)lround(y);
        }
    }
    return n;
}

int main(void) {
    /* atan2 is within 0.3 degrees all the way round. */
    for (int deg = -179; deg <= 180; deg++) {
        const double a = deg * M_PI / 180.0;
        const int32_t got = iqs9151_atan2_d10((int32_t)lround(1000 * sin(a)),
                                              (int32_t)lround(1000 * cos(a)));
        assert(labs(got - deg * 10) <= 3 || labs(labs(got - deg * 10) - 3600) <= 3);
    }
    assert(iqs9151_atan2_d10(0, 0) == 0);

    static uint16_t points[1000][2];
    struct iqs9151_circle circle;
    int started_at;

    /* Two clockwise turns: starts after 300 degrees, then reports the rest. */
    iqs9151_circle_reset(&circle);
    int count = circle_path(points, 2.0, 200.0, 1.0);
    int32_t turned = draw(&circle, points, count, 3000, &started_at);
    assert(started_at > 0 && started_at < count / 2);
    assert(turned > 3600 && turned < 4300);

    /* Counter-clockwise is negative. */
    iqs9151_circle_reset(&circle);
    count = circle_path(points, 2.0, 200.0, -1.0);
    assert(draw(&circle, points, count, 3000, &started_at) < -3600);

    /* One 300-degree arc short of the start never starts. */
    iqs9151_circle_reset(&circle);
    count = circle_path(points, 0.75, 200.0, 1.0);
    assert(draw(&circle, points, count, 3000, &started_at) == 0 && started_at < 0);

    /* A straight move with jitter never turns enough. */
    iqs9151_circle_reset(&circle);
    for (int i = 0; i < 300; i++) {
        points[i][0] = (uint16_t)(100 + i * 3 + (i % 2) * 3);
        points[i][1] = (uint16_t)(1000 + (i % 3));
    }
    assert(draw(&circle, points, 300, 3000, &started_at) == 0 && started_at < 0);

    /* A 2:1 ellipse is round enough. */
    iqs9151_circle_reset(&circle);
    count = ellipse_path(points, 2.0, 200.0, 2.0, 1.0);
    draw(&circle, points, count, 3000, &started_at);
    assert(started_at > 0);

    /* Up and down again, turning the same way at both ends, is no circle. */
    iqs9151_circle_reset(&circle);
    count = back_and_forth(points, 6, 60.0);
    assert(draw(&circle, points, count, 3000, &started_at) == 0 && started_at < 0);

    /* Without the roundness check it would be. */
    iqs9151_circle_reset(&circle);
    for (int i = 0; i < count; i++) {
        bool started;
        (void)iqs9151_circle_update(&circle, points[i][0], points[i][1], 30U, 3000, 0U, 0U, 0U,
                                    &started);
    }
    assert(circle.active);

    /* A small wobble back during the circle does not restart the count. */
    iqs9151_circle_reset(&circle);
    count = circle_path(points, 1.0, 200.0, 1.0);
    static uint16_t wobble[1000][2];
    int n = 0;
    for (int i = 0; i <= 45; i++, n++) {
        wobble[n][0] = points[i][0];
        wobble[n][1] = points[i][1];
    }
    for (int i = 44; i >= 40; i--, n++) {
        wobble[n][0] = points[i][0];
        wobble[n][1] = points[i][1];
    }
    for (int i = 41; i < count; i++, n++) {
        wobble[n][0] = points[i][0];
        wobble[n][1] = points[i][1];
    }
    draw(&circle, wobble, n, 3000, &started_at);
    assert(started_at > 0);

    /* 300 degrees (150 points) in 0.6 s is within 1 s; in 3 s it is not. */
    iqs9151_circle_reset(&circle);
    count = circle_path(points, 2.0, 200.0, 1.0);
    draw_timed(&circle, points, count, 3000, 0U, 4U, 1000U, &started_at);
    assert(started_at > 0);
    iqs9151_circle_reset(&circle);
    assert(draw_timed(&circle, points, count, 3000, 0U, 20U, 1000U, &started_at) == 0 &&
           started_at < 0);

    /* The clock wrapping round makes no difference. */
    iqs9151_circle_reset(&circle);
    draw_timed(&circle, points, count, 3000, UINT32_MAX - 300U, 4U, 1000U, &started_at);
    assert(started_at > 0);

    /* A slow turn, then a quick one the same way: the quick one starts. */
    iqs9151_circle_reset(&circle);
    count = circle_path(points, 3.0, 200.0, 1.0);
    for (int i = 0; i < count; i++) {
        bool started;
        const uint32_t now = i < 120 ? (uint32_t)i * 20U : 2400U + (uint32_t)(i - 120) * 4U;
        (void)iqs9151_circle_update(&circle, points[i][0], points[i][1], 30U, 3000, 40U, now,
                                    1000U, &started);
        if (started) {
            assert(i >= 120);
            break;
        }
    }
    assert(circle.active);
    return 0;
}
