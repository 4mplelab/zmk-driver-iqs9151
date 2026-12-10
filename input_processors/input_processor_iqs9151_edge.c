/*
 * Turns IQS9151 edge gestures into scrolling or behaviors.
 *
 * The driver presses an edge key (IQS9151_EDGE_KEY_*) when a slide along an
 * edge is recognized and keeps reporting the movement as REL_X/REL_Y. While
 * the key is held, this processor turns the movement along the edge into the
 * action assigned to that edge and drops the movement across it. While a mouse
 * button is held on any listener using this processor, edge keys are ignored
 * so the movement stays a cursor move (dragging across both pads).
 *
 * The driver presses and releases a swipe key (IQS9151_EDGE_KEY_SWIPE_*) when a
 * touch moves inward from a swipe edge; this processor runs that edge's swipe
 * binding once.
 *
 * While the driver holds the circle key (IQS9151_EDGE_KEY_CIRCLE, one finger
 * drawing circles), the turning comes as REL_Y and runs the action of
 * IQS9151_EDGE_ZONE_CIRCLE like a slide along a side edge: clockwise is down.
 * The pinch key (IQS9151_EDGE_KEY_PINCH) works the same way with the action of
 * IQS9151_EDGE_ZONE_PINCH: spreading is up.
 *
 * An edge scroll with inertia keeps scrolling after the finger lifts, with the
 * driver's two-finger scroll inertia: the scroll is reported again on the
 * trackpad's input device and slows down until it stops, the finger touches
 * that trackpad again or a mouse button is pressed.
 */

#define DT_DRV_COMPAT zmk_input_processor_iqs9151_edge

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <drivers/input_processor.h>

#include <dt-bindings/zmk/iqs9151_edge.h>
#include <zmk/behavior.h>
#include <zmk/iqs9151_edge_action.h>
#include <zmk/iqs9151_inertia.h>
#include <zmk/keymap.h>
#include <zmk/virtual_key_position.h>

#include "iqs9151_edge_action_math.h"

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define SOURCES CONFIG_ZMK_INPUT_PROCESSOR_IQS9151_EDGE_SOURCES
/* The four edges, the circle and the pinch (IQS9151_EDGE_ZONE_CIRCLE, _PINCH). */
#define EDGES 6
#define MOUSE_BUTTONS 5

/* The driver's two-finger scroll inertia settings, or their defaults. */
#ifdef CONFIG_INPUT_IQS9151_SCROLL_INERTIA_DECAY
#define INERTIA_DECAY CONFIG_INPUT_IQS9151_SCROLL_INERTIA_DECAY
#define INERTIA_RECENT_WINDOW_MS CONFIG_INPUT_IQS9151_SCROLL_INERTIA_RECENT_WINDOW_MS
#define INERTIA_STALE_GAP_MS CONFIG_INPUT_IQS9151_SCROLL_INERTIA_STALE_GAP_MS
#define INERTIA_MIN_SAMPLES CONFIG_INPUT_IQS9151_SCROLL_INERTIA_MIN_SAMPLES
#define INERTIA_MIN_AVG_SPEED CONFIG_INPUT_IQS9151_SCROLL_INERTIA_MIN_AVG_SPEED
#else
#define INERTIA_DECAY 980
#define INERTIA_RECENT_WINDOW_MS 60
#define INERTIA_STALE_GAP_MS 35
#define INERTIA_MIN_SAMPLES 1
#define INERTIA_MIN_AVG_SPEED 4
#endif

/* decay_num changes with iqs9151_edge_inertia_decay_set(), under inertia_lock. */
static struct iqs9151_inertia_params inertia_params = {
    .interval_ms = 10,
    .max_duration_ms = 3000,
    .decay_num = INERTIA_DECAY,
    .decay_den = 1000,
    .fp_shift = 8,
    .start_threshold = 1,
    .min_velocity = 1,
};
static const struct iqs9151_inertia_gate_params inertia_gate = {
    .recent_window_ms = INERTIA_RECENT_WINDOW_MS,
    .stale_gap_ms = INERTIA_STALE_GAP_MS,
    .min_samples = INERTIA_MIN_SAMPLES,
    .min_avg_speed = INERTIA_MIN_AVG_SPEED,
};

struct edge_processor_config {
    uint8_t index;
    uint8_t source;
};

/* The gesture in progress on one source's trackpad. */
struct edge_session {
    bool active;
    uint8_t edge;
    bool fired;
    int32_t accum;
    struct iqs9151_edge_action action;
};

static struct k_spinlock actions_lock;
static struct iqs9151_edge_action actions[SOURCES][EDGES];
static struct iqs9151_edge_action default_actions[SOURCES][EDGES];
static struct edge_session sessions[SOURCES];

/* Scrolling that goes on after an edge scroll with inertia, per source. */
struct edge_inertia {
    struct k_work_delayable work;
    struct iqs9151_motion_history history;
    struct iqs9151_inertia_state state;
    const struct device *dev;
    uint16_t code;
    uint16_t amount;
    int32_t accum;
};

static struct k_spinlock inertia_lock;
static struct edge_inertia inertias[SOURCES];
/* Mouse buttons held, per source; any of them makes edges plain cursor moves. */
static uint8_t held_buttons[SOURCES];

static bool any_button_held(void) {
    for (size_t i = 0; i < SOURCES; i++) {
        if (held_buttons[i] != 0U) {
            return true;
        }
    }
    return false;
}

static bool valid_type(uint8_t type) { return type <= IQS9151_EDGE_ACTION_ONCE; }

static bool is_scroll(uint8_t type) {
    return type == IQS9151_EDGE_ACTION_SCROLL_V || type == IQS9151_EDGE_ACTION_SCROLL_H;
}

uint16_t iqs9151_edge_inertia_decay_get(void) {
    k_spinlock_key_t key = k_spin_lock(&inertia_lock);
    const uint16_t decay = inertia_params.decay_num;
    k_spin_unlock(&inertia_lock, key);
    return decay;
}

int iqs9151_edge_inertia_decay_set(uint16_t per_mille) {
    if (per_mille < IQS9151_EDGE_INERTIA_DECAY_MIN || per_mille > IQS9151_EDGE_INERTIA_DECAY_MAX) {
        return -EINVAL;
    }
    k_spinlock_key_t key = k_spin_lock(&inertia_lock);
    inertia_params.decay_num = per_mille;
    k_spin_unlock(&inertia_lock, key);
    return 0;
}

static void inertia_stop(struct edge_inertia *inertia) {
    k_spinlock_key_t key = k_spin_lock(&inertia_lock);
    iqs9151_inertia_state_reset(&inertia->state);
    iqs9151_motion_history_reset(&inertia->history);
    k_spin_unlock(&inertia_lock, key);
    (void)k_work_cancel_delayable(&inertia->work);
}

static void inertia_work_cb(struct k_work *work) {
    struct k_work_delayable *dwork = k_work_delayable_from_work(work);
    struct edge_inertia *inertia = CONTAINER_OF(dwork, struct edge_inertia, work);
    int32_t along;
    int32_t unused;

    k_spinlock_key_t key = k_spin_lock(&inertia_lock);
    const bool active =
        iqs9151_inertia_advance(&inertia->state, &inertia_params, k_uptime_get(), &along, &unused);
    const int32_t steps = iqs9151_edge_take_steps(&inertia->accum, along, inertia->amount);
    const struct device *dev = inertia->dev;
    const uint16_t code = inertia->code;
    k_spin_unlock(&inertia_lock, key);

    if (steps != 0) {
        /* Back through the listener; this processor passes wheel events on. */
        (void)input_report_rel(dev, code, steps, true, K_NO_WAIT);
    }
    if (active) {
        k_work_schedule(dwork, K_MSEC(inertia_params.interval_ms));
    }
}

/* At the end of an edge scroll with inertia: start it if the slide was fast enough. */
static void inertia_start(struct edge_inertia *inertia, const struct edge_session *session,
                          const struct device *dev) {
    int32_t seed_fp;
    int32_t unused;
    bool started = false;
    const int64_t now = k_uptime_get();

    k_spinlock_key_t key = k_spin_lock(&inertia_lock);
    if (iqs9151_inertia_seed_from_history(&inertia->history, &inertia_params, &inertia_gate, now,
                                          &seed_fp, &unused)) {
        started = iqs9151_inertia_begin(&inertia->state, &inertia_params, seed_fp, 0, now);
    }
    iqs9151_motion_history_reset(&inertia->history);
    inertia->dev = dev;
    inertia->code =
        session->action.type == IQS9151_EDGE_ACTION_SCROLL_V ? INPUT_REL_WHEEL : INPUT_REL_HWHEEL;
    inertia->amount = session->action.amount;
    inertia->accum = session->accum;
    k_spin_unlock(&inertia_lock, key);

    if (started) {
        k_work_schedule(&inertia->work, K_MSEC(inertia_params.interval_ms));
    }
}

uint8_t iqs9151_edge_action_source_count(void) { return SOURCES; }

int iqs9151_edge_action_get(uint8_t source, uint8_t edge, struct iqs9151_edge_action *action) {
    if (source >= SOURCES || edge >= EDGES || action == NULL) {
        return -EINVAL;
    }
    k_spinlock_key_t key = k_spin_lock(&actions_lock);
    *action = actions[source][edge];
    k_spin_unlock(&actions_lock, key);
    return 0;
}

int iqs9151_edge_action_get_default(uint8_t source, uint8_t edge,
                                    struct iqs9151_edge_action *action) {
    if (source >= SOURCES || edge >= EDGES || action == NULL) {
        return -EINVAL;
    }
    *action = default_actions[source][edge];
    return 0;
}

int iqs9151_edge_action_set(uint8_t source, uint8_t edge,
                            const struct iqs9151_edge_action *action) {
    if (source >= SOURCES || edge >= EDGES || action == NULL || !valid_type(action->type) ||
        (action->type != IQS9151_EDGE_ACTION_NONE && action->amount == 0U)) {
        return -EINVAL;
    }
    k_spinlock_key_t key = k_spin_lock(&actions_lock);
    actions[source][edge] = *action;
    k_spin_unlock(&actions_lock, key);
    return 0;
}

/*
 * Edge behaviors run on the system work queue. This processor runs in the input
 * thread, whose stack is small, and a key press goes through every keycode
 * listener (it overflowed a 1024-byte input stack on LisM Pro).
 */
struct edge_invoke {
    struct zmk_behavior_binding binding;
    uint32_t position;
};

K_MSGQ_DEFINE(edge_invoke_msgq, sizeof(struct edge_invoke), 16, 4);

static void invoke_work_cb(struct k_work *work) {
    struct edge_invoke item;

    while (k_msgq_get(&edge_invoke_msgq, &item, K_NO_WAIT) == 0) {
        struct zmk_behavior_binding_event event = {
            .position = item.position,
            .timestamp = k_uptime_get(),
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
            .source = ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL,
#endif
        };
        int ret = zmk_behavior_invoke_binding(&item.binding, event, true);
        if (ret >= 0) {
            ret = zmk_behavior_invoke_binding(&item.binding, event, false);
        }
        if (ret < 0) {
            LOG_WRN("Edge binding %s failed (%d)", item.binding.behavior_dev, ret);
        }
    }
}

static K_WORK_DEFINE(edge_invoke_work, invoke_work_cb);

static void invoke(const struct zmk_behavior_binding *binding, uint32_t position) {
    if (binding->behavior_dev == NULL) {
        return;
    }
    const struct edge_invoke item = {.binding = *binding, .position = position};
    if (k_msgq_put(&edge_invoke_msgq, &item, K_NO_WAIT) != 0) {
        LOG_WRN("Edge binding %s dropped: queue full", binding->behavior_dev);
        return;
    }
    k_work_submit(&edge_invoke_work);
}

/* Drop an event; also neutralized in case a caller ignores STOP. */
static int drop(struct input_event *event) {
    event->value = 0;
    return ZMK_INPUT_PROC_STOP;
}

static int handle_edge_key(struct edge_session *session, struct input_event *event) {
    const uint8_t edge = event->code == IQS9151_EDGE_KEY_CIRCLE  ? IQS9151_EDGE_ZONE_CIRCLE
                         : event->code == IQS9151_EDGE_KEY_PINCH ? IQS9151_EDGE_ZONE_PINCH
                                                                 : event->code - IQS9151_EDGE_KEY_LEFT;
    const uint8_t source = session - sessions;
    struct edge_inertia *inertia = &inertias[source];

    if (!event->value && session->active && is_scroll(session->action.type) &&
        session->action.inertia) {
        inertia_start(inertia, session, event->dev);
    }
    session->active = false;
    if (event->value) {
        inertia_stop(inertia);
    }
    if (event->value && !any_button_held()) {
        (void)iqs9151_edge_action_get(source, edge, &session->action);
        session->active = session->action.type != IQS9151_EDGE_ACTION_NONE;
        session->edge = edge;
        session->fired = false;
        session->accum = 0;
    }
    return drop(event);
}

static int handle_swipe_key(struct edge_session *session, struct input_event *event,
                            uint32_t position) {
    struct iqs9151_edge_action action;

    if (event->value && !any_button_held() &&
        iqs9151_edge_action_get(session - sessions, event->code - IQS9151_EDGE_KEY_SWIPE_LEFT,
                                &action) == 0) {
        invoke(&action.swipe, position);
    }
    return drop(event);
}

static int handle_movement(struct edge_session *session, struct input_event *event,
                           uint32_t position) {
    const bool vertical = session->edge == IQS9151_EDGE_ZONE_LEFT ||
                          session->edge == IQS9151_EDGE_ZONE_RIGHT ||
                          session->edge == IQS9151_EDGE_ZONE_CIRCLE ||
                          session->edge == IQS9151_EDGE_ZONE_PINCH;
    const uint16_t along_code = vertical ? INPUT_REL_Y : INPUT_REL_X;

    if (event->code != along_code) {
        return drop(event);
    }

    const struct iqs9151_edge_action *action = &session->action;
    const int32_t along = iqs9151_edge_along(vertical, event->value, action->reverse);

    switch (action->type) {
    case IQS9151_EDGE_ACTION_SCROLL_V:
    case IQS9151_EDGE_ACTION_SCROLL_H: {
        if (action->inertia) {
            struct edge_inertia *inertia = &inertias[session - sessions];
            k_spinlock_key_t key = k_spin_lock(&inertia_lock);
            iqs9151_motion_history_push(
                &inertia->history, (int16_t)CLAMP(along, INT16_MIN, INT16_MAX), 0, k_uptime_get());
            k_spin_unlock(&inertia_lock, key);
        }
        const int32_t steps = iqs9151_edge_take_steps(&session->accum, along, action->amount);
        if (steps == 0) {
            return drop(event);
        }
        event->code =
            action->type == IQS9151_EDGE_ACTION_SCROLL_V ? INPUT_REL_WHEEL : INPUT_REL_HWHEEL;
        event->value = steps;
        event->sync = true;
        return ZMK_INPUT_PROC_CONTINUE;
    }
    case IQS9151_EDGE_ACTION_STEP: {
        int32_t steps = iqs9151_edge_take_steps(&session->accum, along, action->amount);
        for (; steps > 0; steps--) {
            invoke(&action->bindings[0], position);
        }
        for (; steps < 0; steps++) {
            invoke(&action->bindings[1], position);
        }
        return drop(event);
    }
    case IQS9151_EDGE_ACTION_ONCE:
        if (!session->fired && along != 0) {
            invoke(&action->bindings[along > 0 ? 0 : 1], position);
            session->fired = true;
        }
        return drop(event);
    default:
        return ZMK_INPUT_PROC_CONTINUE;
    }
}

static int edge_processor_handle_event(const struct device *dev, struct input_event *event,
                                       uint32_t param1, uint32_t param2,
                                       struct zmk_input_processor_state *state) {
    ARG_UNUSED(param1);
    ARG_UNUSED(param2);

    const struct edge_processor_config *cfg = dev->config;
    struct edge_session *session = &sessions[cfg->source];
    const uint32_t position =
        ZMK_VIRTUAL_KEY_POSITION_BEHAVIOR_INPUT_PROCESSOR(state->input_device_index, cfg->index);

    if (event->type == INPUT_EV_KEY) {
        if (event->code >= INPUT_BTN_0 && event->code < INPUT_BTN_0 + MOUSE_BUTTONS) {
            WRITE_BIT(held_buttons[cfg->source], event->code - INPUT_BTN_0, event->value != 0);
            if (event->value) {
                /* A drag started: every edge gesture becomes a cursor move. */
                for (size_t i = 0; i < SOURCES; i++) {
                    sessions[i].active = false;
                    inertia_stop(&inertias[i]);
                }
            }
            return ZMK_INPUT_PROC_CONTINUE;
        }
        if ((event->code >= IQS9151_EDGE_KEY_LEFT && event->code <= IQS9151_EDGE_KEY_BOTTOM) ||
            event->code == IQS9151_EDGE_KEY_CIRCLE || event->code == IQS9151_EDGE_KEY_PINCH) {
            return handle_edge_key(session, event);
        }
        if (event->code >= IQS9151_EDGE_KEY_SWIPE_LEFT &&
            event->code <= IQS9151_EDGE_KEY_SWIPE_BOTTOM) {
            return handle_swipe_key(session, event, position);
        }
        return ZMK_INPUT_PROC_CONTINUE;
    }

    if (event->type == INPUT_EV_REL && (event->code == INPUT_REL_X || event->code == INPUT_REL_Y)) {
        if (!session->active) {
            /* Touched again: no more inertia from the last edge scroll. */
            if (inertias[cfg->source].state.active) {
                inertia_stop(&inertias[cfg->source]);
            }
            return ZMK_INPUT_PROC_CONTINUE;
        }
        return handle_movement(session, event, position);
    }
    return ZMK_INPUT_PROC_CONTINUE;
}

static const struct zmk_input_processor_driver_api edge_processor_api = {
    .handle_event = edge_processor_handle_event,
};

#define BINDING_OR_EMPTY(node, idx)                                                                \
    COND_CODE_1(DT_PROP_HAS_IDX(node, bindings, idx), (ZMK_KEYMAP_EXTRACT_BINDING(idx, node)),     \
                ({0}))

/* ZMK_KEYMAP_EXTRACT_BINDING() for the first binding of swipe-bindings. */
#define SWIPE_BINDING(node)                                                                        \
    {                                                                                              \
        .behavior_dev = DEVICE_DT_NAME(DT_PHANDLE_BY_IDX(node, swipe_bindings, 0)),                \
        .param1 = COND_CODE_0(DT_PHA_HAS_CELL_AT_IDX(node, swipe_bindings, 0, param1), (0),        \
                              (DT_PHA_BY_IDX(node, swipe_bindings, 0, param1))),                   \
        .param2 = COND_CODE_0(DT_PHA_HAS_CELL_AT_IDX(node, swipe_bindings, 0, param2), (0),        \
                              (DT_PHA_BY_IDX(node, swipe_bindings, 0, param2))),                   \
    }

#define SWIPE_OR_EMPTY(node)                                                                       \
    COND_CODE_1(DT_NODE_HAS_PROP(node, swipe_bindings), (SWIPE_BINDING(node)), ({0}))

#define CHILD_DEFAULT(node, source)                                                                \
    {                                                                                              \
        .edge = DT_PROP(node, edge),                                                               \
        .action =                                                                                  \
            {                                                                                      \
                .type = DT_PROP(node, action),                                                     \
                .amount = DT_PROP(node, amount),                                                   \
                .reverse = DT_PROP(node, reverse),                                                 \
                .inertia = DT_PROP(node, inertia),                                                 \
                .bindings = {BINDING_OR_EMPTY(node, 0), BINDING_OR_EMPTY(node, 1)},                \
                .swipe = SWIPE_OR_EMPTY(node),                                                     \
            },                                                                                     \
    },

struct edge_default {
    uint8_t edge;
    struct iqs9151_edge_action action;
};

static int edge_processor_init(const struct device *dev) {
    ARG_UNUSED(dev);
    static bool done;
    if (!done) {
        for (size_t i = 0; i < SOURCES; i++) {
            k_work_init_delayable(&inertias[i].work, inertia_work_cb);
        }
        done = true;
    }
    return 0;
}

#define EDGE_PROCESSOR_INST(n)                                                                     \
    BUILD_ASSERT(DT_INST_PROP(n, source) < SOURCES,                                                \
                 "source must be below CONFIG_ZMK_INPUT_PROCESSOR_IQS9151_EDGE_SOURCES");          \
    static const struct edge_default edge_defaults_##n[] = {                                       \
        DT_INST_FOREACH_CHILD_VARGS(n, CHILD_DEFAULT, DT_INST_PROP(n, source))};                   \
    static int edge_processor_init_##n(const struct device *dev) {                                 \
        for (size_t i = 0; i < ARRAY_SIZE(edge_defaults_##n); i++) {                               \
            int ret = iqs9151_edge_action_set(DT_INST_PROP(n, source), edge_defaults_##n[i].edge,  \
                                              &edge_defaults_##n[i].action);                       \
            if (ret < 0) {                                                                         \
                LOG_ERR("Invalid default for edge %u", edge_defaults_##n[i].edge);                 \
                continue;                                                                          \
            }                                                                                      \
            default_actions[DT_INST_PROP(n, source)][edge_defaults_##n[i].edge] =                  \
                edge_defaults_##n[i].action;                                                       \
        }                                                                                          \
        return edge_processor_init(dev);                                                           \
    }                                                                                              \
    static const struct edge_processor_config edge_processor_config_##n = {                        \
        .index = n,                                                                                \
        .source = DT_INST_PROP(n, source),                                                         \
    };                                                                                             \
    DEVICE_DT_INST_DEFINE(n, edge_processor_init_##n, NULL, NULL, &edge_processor_config_##n,      \
                          POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &edge_processor_api);

DT_INST_FOREACH_STATUS_OKAY(EDGE_PROCESSOR_INST)
