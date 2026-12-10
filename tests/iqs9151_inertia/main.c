#include <zmk/iqs9151_inertia.h>

#include <assert.h>
#include <stdint.h>

static const struct iqs9151_inertia_params params = {
    .interval_ms = 10,
    .max_duration_ms = 3000,
    .decay_num = 980,
    .decay_den = 1000,
    .fp_shift = 8,
    .start_threshold = 1,
    .min_velocity = 1,
};
static const struct iqs9151_inertia_gate_params gate = {
    .recent_window_ms = 60,
    .stale_gap_ms = 35,
    .min_samples = 1,
    .min_avg_speed = 4,
};

int main(void) {
    struct iqs9151_motion_history history;
    struct iqs9151_inertia_state state;
    int32_t vx;
    int32_t vy;
    int32_t out_x;
    int32_t out_y;

    /* 20 units every 10 ms seeds 20 units per interval. */
    iqs9151_motion_history_reset(&history);
    for (int64_t ms = 0; ms <= 40; ms += 10) {
        iqs9151_motion_history_push(&history, 20, 0, ms);
    }
    assert(iqs9151_inertia_seed_from_history(&history, &params, &gate, 45, &vx, &vy));
    assert(vx == 25 << 8 && vy == 0); /* 100 units over the 40 ms span. */

    /* Lifting long after the last sample, or sliding slowly, starts nothing. */
    assert(!iqs9151_inertia_seed_from_history(&history, &params, &gate, 80, &vx, &vy));
    iqs9151_motion_history_reset(&history);
    iqs9151_motion_history_push(&history, 1, 0, 0);
    iqs9151_motion_history_push(&history, 1, 0, 30);
    assert(!iqs9151_inertia_seed_from_history(&history, &params, &gate, 35, &vx, &vy));

    /* The output slows down and stops. */
    iqs9151_inertia_state_reset(&state);
    assert(iqs9151_inertia_begin(&state, &params, 20 << 8, 0, 0));
    assert(iqs9151_inertia_advance(&state, &params, 10, &out_x, &out_y));
    assert(out_x == 20 && out_y == 0);
    int32_t total = out_x;
    int32_t last = out_x;
    int64_t now = 10;
    while (iqs9151_inertia_advance(&state, &params, now += 10, &out_x, &out_y)) {
        assert(out_x <= last + 1);
        last = out_x;
        total += out_x;
    }
    total += out_x;
    assert(!state.active);
    assert(total > 200 && total < 1000);

    /* Below the start threshold nothing starts. */
    assert(!iqs9151_inertia_begin(&state, &params, 0, 0, 0));
    return 0;
}
