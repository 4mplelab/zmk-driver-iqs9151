#pragma once

/*
 * Inertia shared by the driver's cursor and two-finger scroll and by the edge
 * input processor's edge scrolling. Recent motion samples decide whether
 * inertia starts and its initial velocity; the velocity then decays every
 * interval. Velocities are fixed point with `fp_shift` fraction bits.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define IQS9151_INERTIA_MOTION_HISTORY_SIZE 12

struct iqs9151_inertia_params {
    uint16_t interval_ms;
    uint16_t max_duration_ms;
    uint16_t decay_num;
    uint16_t decay_den;
    uint8_t fp_shift;
    int16_t start_threshold;
    int16_t min_velocity;
    uint16_t ema_alpha;
};
struct iqs9151_inertia_gate_params {
    uint16_t recent_window_ms;
    uint16_t stale_gap_ms;
    uint8_t min_samples;
    int16_t min_avg_speed;
};
struct iqs9151_inertia_state {
    bool active;
    int32_t vx_fp;
    int32_t vy_fp;
    int32_t accum_x_fp;
    int32_t accum_y_fp;
    int64_t last_ms;
    uint32_t elapsed_ms;
};

struct iqs9151_motion_sample {
    int64_t ms;
    int16_t x;
    int16_t y;
};
struct iqs9151_motion_history {
    struct iqs9151_motion_sample samples[IQS9151_INERTIA_MOTION_HISTORY_SIZE];
    uint8_t head;
    uint8_t count;
};

static inline int32_t iqs9151_inertia_abs32(int32_t value) { return (value < 0) ? -value : value; }

static inline void iqs9151_motion_history_reset(struct iqs9151_motion_history *history) {
    memset(history, 0, sizeof(*history));
}

static inline void iqs9151_motion_history_push(struct iqs9151_motion_history *history,
                                               int16_t sample_x, int16_t sample_y, int64_t now_ms) {
    struct iqs9151_motion_sample *entry;

    if (sample_x == 0 && sample_y == 0) {
        return;
    }

    entry = &history->samples[history->head];
    entry->ms = now_ms;
    entry->x = sample_x;
    entry->y = sample_y;

    history->head = (uint8_t)((history->head + 1U) % IQS9151_INERTIA_MOTION_HISTORY_SIZE);
    if (history->count < IQS9151_INERTIA_MOTION_HISTORY_SIZE) {
        history->count++;
    }
}

/* The starting velocity from the recent samples, or false when too slow or stale. */
static inline bool iqs9151_inertia_seed_from_history(const struct iqs9151_motion_history *history,
                                                     const struct iqs9151_inertia_params *params,
                                                     const struct iqs9151_inertia_gate_params *gate,
                                                     int64_t now_ms, int32_t *seed_vx_fp,
                                                     int32_t *seed_vy_fp) {
    struct iqs9151_motion_sample recent[IQS9151_INERTIA_MOTION_HISTORY_SIZE];
    uint8_t recent_count = 0U;
    int32_t total_x = 0;
    int32_t total_y = 0;
    int64_t latest_ms;
    int64_t earliest_ms;
    int64_t span_ms;
    int32_t avg_speed;
    int32_t dominant_total;
    uint8_t consistent_count = 0U;

    for (uint8_t i = 0U; i < history->count; i++) {
        const uint8_t idx =
            (uint8_t)((history->head + IQS9151_INERTIA_MOTION_HISTORY_SIZE - 1U - i) %
                      IQS9151_INERTIA_MOTION_HISTORY_SIZE);
        const struct iqs9151_motion_sample *entry = &history->samples[idx];
        const int64_t elapsed_ms = now_ms - entry->ms;

        if (elapsed_ms > gate->recent_window_ms) {
            break;
        }

        recent[recent_count++] = *entry;
    }

    if (recent_count == 0U || recent_count < gate->min_samples) {
        return false;
    }

    latest_ms = recent[0].ms;
    if ((now_ms - latest_ms) > gate->stale_gap_ms) {
        return false;
    }

    earliest_ms = recent[recent_count - 1U].ms;
    for (uint8_t i = 0U; i < recent_count; i++) {
        total_x += recent[i].x;
        total_y += recent[i].y;
    }

    if (total_x == 0 && total_y == 0) {
        return false;
    }

    if (iqs9151_inertia_abs32(total_x) >= iqs9151_inertia_abs32(total_y)) {
        dominant_total = total_x;
        for (uint8_t i = 0U; i < recent_count; i++) {
            if ((recent[i].x > 0 && dominant_total > 0) ||
                (recent[i].x < 0 && dominant_total < 0)) {
                consistent_count++;
            }
        }
    } else {
        dominant_total = total_y;
        for (uint8_t i = 0U; i < recent_count; i++) {
            if ((recent[i].y > 0 && dominant_total > 0) ||
                (recent[i].y < 0 && dominant_total < 0)) {
                consistent_count++;
            }
        }
    }

    if (consistent_count < gate->min_samples) {
        return false;
    }

    span_ms = latest_ms - earliest_ms;
    if (span_ms < params->interval_ms) {
        span_ms = params->interval_ms;
    }

    avg_speed =
        (int32_t)(((int64_t)(iqs9151_inertia_abs32(total_x) + iqs9151_inertia_abs32(total_y)) *
                   params->interval_ms) /
                  span_ms);
    if (avg_speed < gate->min_avg_speed) {
        return false;
    }

    *seed_vx_fp =
        (int32_t)((((int64_t)total_x * params->interval_ms) << params->fp_shift) / span_ms);
    *seed_vy_fp =
        (int32_t)((((int64_t)total_y * params->interval_ms) << params->fp_shift) / span_ms);
    return true;
}

static inline void iqs9151_inertia_state_reset(struct iqs9151_inertia_state *state) {
    state->active = false;
    state->vx_fp = 0;
    state->vy_fp = 0;
    state->accum_x_fp = 0;
    state->accum_y_fp = 0;
    state->last_ms = 0;
    state->elapsed_ms = 0U;
}

/* Start from a seed velocity; false when both axes are below the start threshold. */
static inline bool iqs9151_inertia_begin(struct iqs9151_inertia_state *state,
                                         const struct iqs9151_inertia_params *params, int32_t vx_fp,
                                         int32_t vy_fp, int64_t now_ms) {
    const int32_t threshold_fp = (int32_t)params->start_threshold << params->fp_shift;
    const int32_t start_vx_fp = (iqs9151_inertia_abs32(vx_fp) >= threshold_fp) ? vx_fp : 0;
    const int32_t start_vy_fp = (iqs9151_inertia_abs32(vy_fp) >= threshold_fp) ? vy_fp : 0;

    if (start_vx_fp == 0 && start_vy_fp == 0) {
        return false;
    }

    state->vx_fp = start_vx_fp;
    state->vy_fp = start_vy_fp;
    state->accum_x_fp = 0;
    state->accum_y_fp = 0;
    state->elapsed_ms = 0U;
    state->last_ms = now_ms;
    state->active = true;
    return true;
}

/*
 * Advance to `now_ms`: the whole movement to output goes to out_x/out_y.
 * Returns false once inertia has ended (the last output may still be nonzero).
 */
static inline bool iqs9151_inertia_advance(struct iqs9151_inertia_state *state,
                                           const struct iqs9151_inertia_params *params,
                                           int64_t now_ms, int32_t *out_x, int32_t *out_y) {
    int64_t dt_ms;
    uint32_t steps;

    if (!state->active) {
        *out_x = 0;
        *out_y = 0;
        return false;
    }

    dt_ms = now_ms - state->last_ms;
    if (dt_ms <= 0) {
        dt_ms = params->interval_ms;
    }
    steps = (uint32_t)((dt_ms + params->interval_ms - 1) / params->interval_ms);
    if (steps == 0U) {
        steps = 1U;
    }

    for (uint32_t i = 0U; i < steps; i++) {
        state->accum_x_fp += state->vx_fp;
        state->accum_y_fp += state->vy_fp;
        state->vx_fp = (state->vx_fp * params->decay_num) / params->decay_den;
        state->vy_fp = (state->vy_fp * params->decay_num) / params->decay_den;
    }

    state->last_ms = now_ms;
    state->elapsed_ms += steps * params->interval_ms;

    *out_x = state->accum_x_fp >> params->fp_shift;
    *out_y = state->accum_y_fp >> params->fp_shift;
    state->accum_x_fp -= (*out_x) << params->fp_shift;
    state->accum_y_fp -= (*out_y) << params->fp_shift;

    const int32_t min_v_fp = (int32_t)(params->min_velocity << params->fp_shift);
    if (state->elapsed_ms >= params->max_duration_ms ||
        (iqs9151_inertia_abs32(state->vx_fp) < min_v_fp &&
         iqs9151_inertia_abs32(state->vy_fp) < min_v_fp)) {
        state->active = false;
        return false;
    }

    return true;
}
