/*
 * File:   IQS9151.c
 * Author: ShiniNet
 */
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include "iqs9151_circle.h"
#include "iqs9151_init.h"
#include "iqs9151_electrodes.h"
#include "iqs9151_edge.h"
#include "iqs9151_regs.h"
#include "iqs9151_test.h"

#include <dt-bindings/zmk/iqs9151_edge.h>
#include <zmk/iqs9151_edge_config.h>
#include <zmk/iqs9151_gesture.h>
#include <zmk/iqs9151_inertia.h>
#include <zmk/iqs9151_touch.h>

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

LOG_MODULE_REGISTER(iqs9151, CONFIG_INPUT_IQS9151_LOG_LEVEL);

#define DT_DRV_COMPAT azoteq_iqs9151

#define IQS9151_I2C_CHUNK_SIZE 30
#define IQS9151_RSTD_DELAY_MS 100
#define IQS9151_ATI_TIMEOUT_MS 5000
#define IQS9151_ATI_POLL_INTERVAL_MS 10
#define INERTIA_FP_SHIFT 8
#define EMA_FP_SHIFT INERTIA_FP_SHIFT
#define EMA_ALPHA_DEN (1 << EMA_FP_SHIFT)
#define IQS9151_FRAME_READ_SIZE 28
/*
 * Runtime writes go outside the RDY window, where the device clock-stretches
 * or NACKs (for instance while an ATI runs), so they are retried.
 */
#define IQS9151_FORCED_RETRIES 50
#define IQS9151_FORCED_RETRY_MS 5
#define IQS9151_RUNTIME_ATI_TIMEOUT_MS 2000
/* Channel counts read while monitoring the touch signal. */
#define IQS9151_TOUCH_CHANNELS_MAX 64
#define IQS9151_TOUCH_SIGNAL_INTERVAL_MS 100

/* X resolution of the pad that the built-in configuration was made for. */
#define IQS9151_LEGACY_RESOLUTION_X 2457

#define SCROLL_INERTIA_INTERVAL_MS 10
#define SCROLL_INERTIA_MAX_DURATION_MS 3000
#define SCROLL_INERTIA_DECAY_NUM CONFIG_INPUT_IQS9151_SCROLL_INERTIA_DECAY
#define SCROLL_INERTIA_DECAY_DEN 1000
#define SCROLL_INERTIA_START_THRESHOLD 1
#define SCROLL_INERTIA_MIN_VELOCITY 1
#define SCROLL_EMA_ALPHA 10
#define SCROLL_INERTIA_RECENT_WINDOW_MS CONFIG_INPUT_IQS9151_SCROLL_INERTIA_RECENT_WINDOW_MS
#define SCROLL_INERTIA_STALE_GAP_MS CONFIG_INPUT_IQS9151_SCROLL_INERTIA_STALE_GAP_MS
#define SCROLL_INERTIA_MIN_SAMPLES CONFIG_INPUT_IQS9151_SCROLL_INERTIA_MIN_SAMPLES
#define SCROLL_INERTIA_MIN_AVG_SPEED CONFIG_INPUT_IQS9151_SCROLL_INERTIA_MIN_AVG_SPEED

#define CURSOR_INERTIA_INTERVAL_MS 10
#define CURSOR_INERTIA_MAX_DURATION_MS 3000
#define CURSOR_INERTIA_DECAY_NUM CONFIG_INPUT_IQS9151_CURSOR_INERTIA_DECAY
#define CURSOR_INERTIA_DECAY_DEN 1000
#define CURSOR_INERTIA_START_THRESHOLD 2
#define CURSOR_INERTIA_MIN_VELOCITY 2
#define CURSOR_EMA_ALPHA 30
#define CURSOR_INERTIA_RECENT_WINDOW_MS CONFIG_INPUT_IQS9151_CURSOR_INERTIA_RECENT_WINDOW_MS
#define CURSOR_INERTIA_STALE_GAP_MS CONFIG_INPUT_IQS9151_CURSOR_INERTIA_STALE_GAP_MS
#define CURSOR_INERTIA_MIN_SAMPLES CONFIG_INPUT_IQS9151_CURSOR_INERTIA_MIN_SAMPLES
#define CURSOR_INERTIA_MIN_AVG_SPEED CONFIG_INPUT_IQS9151_CURSOR_INERTIA_MIN_AVG_SPEED
#define IQS9151_TAP_REENTRY_WINDOW_MS 30
#define TWO_FINGER_TAPDRAG_GAP_MAX_MS CONFIG_INPUT_IQS9151_2F_TAPDRAG_GAP_MAX_MS
#define TWO_FINGER_CLICK_HOLD_MAX_MS TWO_FINGER_TAPDRAG_GAP_MAX_MS
#define THREE_FINGER_TAPDRAG_GAP_MAX_MS CONFIG_INPUT_IQS9151_3F_TAPDRAG_GAP_MAX_MS
#define THREE_FINGER_CLICK_HOLD_MAX_MS THREE_FINGER_TAPDRAG_GAP_MAX_MS
#define TWO_FINGER_RELEASE_PENDING_MAX_MS 150
#define THREE_FINGER_RELEASE_PENDING_MAX_MS 150
#define TWO_FINGER_ONE_LEAD_MAX_MS 120
#define THREE_FINGER_ONE_LEAD_MAX_MS 120
#define THREE_FINGER_TWO_LEAD_MAX_MS 120
#define IQS9151_FINGER_HISTORY_SIZE 5
#define THREE_FINGER_TAP_MAX_MS CONFIG_INPUT_IQS9151_3F_TAP_MAX_MS
#define THREE_FINGER_TAP_MOVE CONFIG_INPUT_IQS9151_3F_TAP_MOVE
#define TWO_FINGER_SCROLL_START_MOVE CONFIG_INPUT_IQS9151_2F_SCROLL_START_MOVE
#define TWO_FINGER_PINCH_START_DISTANCE CONFIG_INPUT_IQS9151_2F_PINCH_START_DISTANCE
#define TWO_FINGER_PINCH_WHEEL_DIV 12
#define TWO_FINGER_PINCH_WHEEL_GAIN_X10 CONFIG_INPUT_IQS9151_2F_PINCH_WHEEL_GAIN_X10
#define TWO_FINGER_PINCH_WHEEL_GAIN_DEN 10

struct iqs9151_config {
    struct i2c_dt_spec i2c;
    struct gpio_dt_spec irq_gpio;
    bool custom_electrodes;
    struct iqs9151_electrodes electrodes;
    uint16_t resolution_x;
    /* Y is the shorter output axis (see narrow_is_y). */
    bool narrow_is_y;
};
struct iqs9151_frame {
    int16_t rel_x;
    int16_t rel_y;
    uint16_t info_flags;
    uint16_t trackpad_flags;
    uint8_t finger_count;
    uint16_t finger1_x;
    uint16_t finger1_y;
    uint16_t finger2_x;
    uint16_t finger2_y;
};
enum iqs9151_two_finger_mode {
    IQS9151_2F_MODE_NONE = 0,
    IQS9151_2F_MODE_SCROLL,
    IQS9151_2F_MODE_PINCH,
};
struct iqs9151_one_finger_state {
    bool active;
    bool hold_sent;
    bool tap_candidate;
    bool hold_candidate;
    bool tapdrag_second_touch;
    int64_t down_ms;
    int32_t dx;
    int32_t dy;
    uint16_t last_x;
    uint16_t last_y;
};
struct iqs9151_two_finger_state {
    bool active;
    bool hold_sent;
    bool tap_candidate;
    bool hold_candidate;
    bool tapdrag_second_touch;
    bool release_pending;
    int64_t down_ms;
    int64_t release_pending_ms;
    int32_t centroid_dx;
    int32_t centroid_dy;
    int32_t distance_delta;
    int32_t centroid_last_x;
    int32_t centroid_last_y;
    int32_t distance_last;
    int32_t pinch_wheel_remainder;
    enum iqs9151_two_finger_mode mode;
};
struct iqs9151_two_finger_result {
    bool scroll_active;
    bool scroll_started;
    bool scroll_ended;
    bool pinch_active;
    bool pinch_started;
    bool pinch_ended;
    int16_t scroll_x;
    int16_t scroll_y;
    int16_t pinch_wheel;
    /* Change in the fingers' distance this frame. */
    int16_t pinch_step;
};
struct iqs9151_finger_history_entry {
    int64_t ms;
    uint8_t finger_count;
};
#ifdef CONFIG_INPUT_IQS9151_EDGE_GESTURES
enum iqs9151_edge_state {
    IQS9151_EDGE_STATE_IDLE = 0,
    /* Touch started on an edge: cursor movement is held in pending_x/y. */
    IQS9151_EDGE_STATE_CANDIDATE,
    /* Slide recognized: the edge key is pressed until the finger lifts. */
    IQS9151_EDGE_STATE_ACTIVE,
    /* Moved across the edge first: normal cursor until the finger lifts. */
    IQS9151_EDGE_STATE_PASSED,
    /* Moved inward from a swipe edge: no cursor until the finger lifts. */
    IQS9151_EDGE_STATE_SWIPE,
};

struct iqs9151_edge_gesture {
    enum iqs9151_edge_state state;
    enum iqs9151_edge edge;
    uint16_t start_x;
    uint16_t start_y;
    int32_t pending_x;
    int32_t pending_y;
    bool swipe_sent;
    bool cancel_inertia;
};
#endif

/*
 * As a finger lifts, its contact shrinks toward the fingertip and the reported
 * position slides that way, which nudges the cursor just before release. With
 * a lift delay, one-finger movement is sent that many milliseconds late, in
 * order, and whatever has not been sent when the finger lifts is dropped.
 */
#define LIFT_DELAY_SLOTS 8
struct iqs9151_lift_delay {
    int64_t times[LIFT_DELAY_SLOTS];
    int16_t xs[LIFT_DELAY_SLOTS];
    int16_t ys[LIFT_DELAY_SLOTS];
    uint8_t head;
    uint8_t count;
};

struct iqs9151_data {
    const struct device *dev;
    struct iqs9151_lift_delay lift_delay;
    /* Where edge zones are measured from; see CONFIG_INPUT_IQS9151_EDGE_MIN_X. */
    struct iqs9151_edge_bounds edge_bounds;
    /* The narrow side of the pad is Y (a wide pad) rather than X. */
    bool narrow_is_y;
    /* Fractions left over by the narrow-side cursor speed, x100. */
    int32_t cursor_narrow_remainder;
    int32_t inertia_narrow_remainder;
    struct gpio_callback gpio_cb;
    struct k_work work;
    struct k_work_delayable one_finger_click_work;
    struct k_work_delayable two_finger_click_work;
    struct k_work_delayable three_finger_click_work;
    struct k_work_delayable inertia_scroll_work;
    struct k_work_delayable inertia_cursor_work;
    struct iqs9151_inertia_state inertia_scroll;
    struct iqs9151_inertia_state inertia_cursor;
    int32_t scroll_ema_x_fp;
    int32_t scroll_ema_y_fp;
    int32_t cursor_ema_x_fp;
    int32_t cursor_ema_y_fp;
    struct iqs9151_motion_history scroll_motion_history;
    struct iqs9151_motion_history cursor_motion_history;
    struct iqs9151_one_finger_state one_finger;
    struct iqs9151_two_finger_state two_finger;
    bool one_finger_click_pending;
    int64_t one_finger_click_pending_ms;
    bool two_finger_click_pending;
    int64_t two_finger_click_pending_ms;
    bool three_finger_click_pending;
    int64_t three_finger_click_pending_ms;
    bool two_finger_one_lead_valid;
    bool two_finger_tail_suppresses_cursor;
    bool three_finger_one_lead_valid;
    bool three_finger_two_lead_valid;
    struct iqs9151_frame prev_frame;
    struct iqs9151_gesture_config gesture;
    /* Runtime sensitivity: what was asked for, and what the device runs. */
    struct k_work touch_work;
    struct iqs9151_touch_config touch_requested;
    struct iqs9151_touch_status touch_status;
    struct iqs9151_touch_signal touch_signal;
    int64_t touch_monitor_until_ms;
    int64_t touch_signal_last_ms;
    /* The key held during the current pinch: INPUT_BTN_7 or IQS9151_EDGE_KEY_PINCH. */
    uint16_t pinch_key;
#ifdef CONFIG_INPUT_IQS9151_EDGE_GESTURES
    struct iqs9151_edge_config edge_config;
    struct iqs9151_edge_gesture edge_gesture;
#endif
#ifdef CONFIG_INPUT_IQS9151_CIRCLE_SCROLL
    struct iqs9151_circle circle;
    /* Turning not yet reported, in tenths of a degree. */
    int32_t circle_remainder;
    bool circle_cancel_inertia;
#endif
#ifdef CONFIG_INPUT_IQS9151_EDGE_DIAGNOSTICS
    enum iqs9151_edge edge_candidate;
    uint16_t edge_start_x;
    uint16_t edge_start_y;
    bool edge_recognized;
    int64_t edge_last_sample_log_ms;
#endif
    bool three_active;
    bool three_hold_sent;
    bool three_swipe_sent;
    bool three_tap_candidate;
    bool three_hold_candidate;
    bool three_tapdrag_second_touch;
    bool three_release_pending;
    bool three_have_last;
    int64_t three_down_ms;
    int64_t three_release_pending_ms;
    int32_t three_dx;
    int32_t three_dy;
    uint16_t three_last_x;
    uint16_t three_last_y;
    uint16_t hold_button;
    struct iqs9151_finger_history_entry finger_history[IQS9151_FINGER_HISTORY_SIZE];
    uint8_t finger_history_head;
    uint8_t finger_history_count;
};

#ifdef CONFIG_INPUT_IQS9151_TEST
static struct {
    iqs9151_test_event_hook_t hook;
    void *user_data;
} iqs9151_test_hook;
#endif

static int iqs9151_report_key_event(const struct device *dev, uint16_t code,
                                    int32_t value, bool sync, k_timeout_t timeout) {
#ifdef CONFIG_INPUT_IQS9151_TEST
    if (iqs9151_test_hook.hook != NULL) {
        const struct iqs9151_test_event event = {
            .type = IQS9151_TEST_EVENT_KEY,
            .dev = dev,
            .code = code,
            .value = !!value,
            .sync = sync,
            .timeout = timeout,
        };
        iqs9151_test_hook.hook(&event, iqs9151_test_hook.user_data);
        return 0;
    }
#endif
    return input_report_key(dev, code, value, sync, timeout);
}

static int iqs9151_report_rel_event(const struct device *dev, uint16_t code,
                                    int32_t value, bool sync, k_timeout_t timeout) {
#ifdef CONFIG_INPUT_IQS9151_TEST
    if (iqs9151_test_hook.hook != NULL) {
        const struct iqs9151_test_event event = {
            .type = IQS9151_TEST_EVENT_REL,
            .dev = dev,
            .code = code,
            .value = value,
            .sync = sync,
            .timeout = timeout,
        };
        iqs9151_test_hook.hook(&event, iqs9151_test_hook.user_data);
        return 0;
    }
#endif
    return input_report_rel(dev, code, value, sync, timeout);
}

static const uint8_t iqs9151_alp_compensation[] = {
    ALP_COMPENSATION_RX0_0,  ALP_COMPENSATION_RX0_1,  ALP_COMPENSATION_RX1_0,
    ALP_COMPENSATION_RX1_1,  ALP_COMPENSATION_RX2_0,  ALP_COMPENSATION_RX2_1,
    ALP_COMPENSATION_RX3_0,  ALP_COMPENSATION_RX3_1,  ALP_COMPENSATION_RX4_0,
    ALP_COMPENSATION_RX4_1,  ALP_COMPENSATION_RX5_0,  ALP_COMPENSATION_RX5_1,
    ALP_COMPENSATION_RX6_0,  ALP_COMPENSATION_RX6_1,  ALP_COMPENSATION_RX7_0,
    ALP_COMPENSATION_RX7_1,  ALP_COMPENSATION_RX8_0,  ALP_COMPENSATION_RX8_1,
    ALP_COMPENSATION_RX9_0,  ALP_COMPENSATION_RX9_1,  ALP_COMPENSATION_RX10_0,
    ALP_COMPENSATION_RX10_1, ALP_COMPENSATION_RX11_0, ALP_COMPENSATION_RX11_1,
    ALP_COMPENSATION_RX12_0, ALP_COMPENSATION_RX12_1,
};
static const uint8_t iqs9151_main_config[] = {
    MINOR_VERSION,
    MAJOR_VERSION,
    TP_ATI_MULTDIV_L,
    TP_ATI_MULTDIV_H,
    ALP_ATI_COARSE_RX0_L,
    ALP_ATI_COARSE_RX0_H,
    ALP_ATI_COARSE_RX1_L,
    ALP_ATI_COARSE_RX1_H,
    ALP_ATI_COARSE_RX2_L,
    ALP_ATI_COARSE_RX2_H,
    ALP_ATI_COARSE_RX3_L,
    ALP_ATI_COARSE_RX3_H,
    ALP_ATI_COARSE_RX4_L,
    ALP_ATI_COARSE_RX4_H,
    ALP_ATI_COARSE_RX5_L,
    ALP_ATI_COARSE_RX5_H,
    ALP_ATI_COARSE_RX6_L,
    ALP_ATI_COARSE_RX6_H,
    ALP_ATI_COARSE_RX7_L,
    ALP_ATI_COARSE_RX7_H,
    ALP_ATI_COARSE_RX8_L,
    ALP_ATI_COARSE_RX8_H,
    ALP_ATI_COARSE_RX9_L,
    ALP_ATI_COARSE_RX9_H,
    ALP_ATI_COARSE_RX10_L,
    ALP_ATI_COARSE_RX10_H,
    ALP_ATI_COARSE_RX11_L,
    ALP_ATI_COARSE_RX11_H,
    ALP_ATI_COARSE_RX12_L,
    ALP_ATI_COARSE_RX12_H,
    TP_ATI_TARGET_0,
    TP_ATI_TARGET_1,
    ALP_ATI_TARGET_0,
    ALP_ATI_TARGET_1,
    ALP_BASE_TARGET_0,
    ALP_BASE_TARGET_1,
    TP_NEG_DELTA_REATI_0,
    TP_NEG_DELTA_REATI_1,
    TP_POS_DELTA_REATI_0,
    TP_POS_DELTA_REATI_1,
    TP_REF_DRIFT_LIMIT,
    ALP_LTA_DRIFT_LIMIT,
    ACTIVE_MODE_SAMPLING_PERIOD_0,
    ACTIVE_MODE_SAMPLING_PERIOD_1,
    IDLE_TOUCH_MODE_SAMPLING_PERIOD_0,
    IDLE_TOUCH_MODE_SAMPLING_PERIOD_1,
    IDLE_MODE_SAMPLING_PERIOD_0,
    IDLE_MODE_SAMPLING_PERIOD_1,
    LP1_MODE_SAMPLING_PERIOD_0,
    LP1_MODE_SAMPLING_PERIOD_1,
    LP2_MODE_SAMPLING_PERIOD_0,
    LP2_MODE_SAMPLING_PERIOD_1,
    STATIONARY_TOUCH_TIMEOUT_0,
    STATIONARY_TOUCH_TIMEOUT_1,
    IDLE_TOUCH_MODE_TIMEOUT_0,
    IDLE_TOUCH_MODE_TIMEOUT_1,
    IDLE_MODE_TIMEOUT_0,
    IDLE_MODE_TIMEOUT_1,
    LP1_MODE_TIMEOUT_0,
    LP1_MODE_TIMEOUT_1,
    ACTIVE_MODE_TIMEOUT_0,
    ACTIVE_MODE_TIMEOUT_1,
    REATI_RETRY_TIME,
    REF_UPDATE_TIME,
    I2C_TIMEOUT_0,
    I2C_TIMEOUT_1,
    SNAP_TIMEOUT,
    OPEN_TIMING,
    SYSTEM_CONTROL_0,
    SYSTEM_CONTROL_1,
    CONFIG_SETTINGS_0,
    CONFIG_SETTINGS_1,
    OTHER_SETTINGS_0,
    OTHER_SETTINGS_1,
    ALP_SETUP_0,
    ALP_SETUP_1,
    ALP_SETUP_2,
    ALP_SETUP_3,
    ALP_TX_ENABLE_0,
    ALP_TX_ENABLE_1,
    ALP_TX_ENABLE_2,
    ALP_TX_ENABLE_3,
    ALP_TX_ENABLE_4,
    ALP_TX_ENABLE_5,
    TRACKPAD_TOUCH_SET_THRESHOLD,
    TRACKPAD_TOUCH_CLEAR_THRESHOLD,
    ALP_THRESHOLD,
    ALP_AUTOPROX_THRESHOLD,
    ALP_SET_DEBOUNCE,
    ALP_CLEAR_DEBOUNCE,
    SNAP_SET_THRESHOLD,
    SNAP_CLEAR_THRESHOLD,
    ALP_COUNT_BETA_LP1,
    ALP_LTA_BETA_LP1,
    ALP_COUNT_BETA_LP2,
    ALP_LTA_BETA_LP2,
    TP_FRAC,
    TP_PERIOD1,
    TP_PERIOD2,
    ALP_FRAC,
    ALP_PERIOD1,
    ALP_PERIOD2,
    TRACKPAD_HARDWARE_SETTINGS_0,
    TRACKPAD_HARDWARE_SETTINGS_1,
    ALP_HARDWARE_SETTINGS_0,
    ALP_HARDWARE_SETTINGS_1,
    TRACKPAD_SETTINGS_0_0,
    TRACKPAD_SETTINGS_0_1,
    TRACKPAD_SETTINGS_1_0,
    TRACKPAD_SETTINGS_1_1,
    X_RESOLUTION_0,
    X_RESOLUTION_1,
    Y_RESOLUTION_0,
    Y_RESOLUTION_1,
    XY_DYNAMIC_FILTER_BOTTOM_SPEED_0,
    XY_DYNAMIC_FILTER_BOTTOM_SPEED_1,
    XY_DYNAMIC_FILTER_TOP_SPEED_0,
    XY_DYNAMIC_FILTER_TOP_SPEED_1,
    XY_DYNAMIC_FILTER_BOTTOM_BETA,
    XY_DYNAMIC_FILTER_STATIC_FILTER_BETA,
    STATIONARY_TOUCH_MOV_THRESHOLD,
    FINGER_SPLIT_FACTOR,
    X_TRIM_VALUE,
    Y_TRIM_VALUE,
    JITTER_FILTER_DELTA,
    FINGER_CONFIDENCE_THRESHOLD,
};
BUILD_ASSERT(IQS9151_MAIN_CONFIG_START == IQS9151_ADDR_SETTINGS_MINOR);
BUILD_ASSERT(sizeof(iqs9151_main_config) == 0x11F6U - IQS9151_MAIN_CONFIG_START);
static const uint8_t iqs9151_rxtx_map[] = {
    RX_TX_MAP_0,  RX_TX_MAP_1,  RX_TX_MAP_2,  RX_TX_MAP_3,  RX_TX_MAP_4,
    RX_TX_MAP_5,  RX_TX_MAP_6,  RX_TX_MAP_7,  RX_TX_MAP_8,  RX_TX_MAP_9,
    RX_TX_MAP_10, RX_TX_MAP_11, RX_TX_MAP_12, RX_TX_MAP_13, RX_TX_MAP_14,
    RX_TX_MAP_15, RX_TX_MAP_16, RX_TX_MAP_17, RX_TX_MAP_18, RX_TX_MAP_19,
    RX_TX_MAP_20, RX_TX_MAP_21, RX_TX_MAP_22, RX_TX_MAP_23, RX_TX_MAP_24,
    RX_TX_MAP_25, RX_TX_MAP_26, RX_TX_MAP_27, RX_TX_MAP_28, RX_TX_MAP_29,
    RX_TX_MAP_30, RX_TX_MAP_31, RX_TX_MAP_32, RX_TX_MAP_33, RX_TX_MAP_34,
    RX_TX_MAP_35, RX_TX_MAP_36, RX_TX_MAP_37, RX_TX_MAP_38, RX_TX_MAP_39,
    RX_TX_MAP_40, RX_TX_MAP_41, RX_TX_MAP_42, RX_TX_MAP_43, RX_TX_MAP_44,
    RX_TX_OPEN,
};
static const uint8_t iqs9151_channel_disable[] = {
    TPCHANNELDISABLE_0,  TPCHANNELDISABLE_1,  TPCHANNELDISABLE_2,
    TPCHANNELDISABLE_3,  TPCHANNELDISABLE_4,  TPCHANNELDISABLE_5,
    TPCHANNELDISABLE_6,  TPCHANNELDISABLE_7,  TPCHANNELDISABLE_8,
    TPCHANNELDISABLE_9,  TPCHANNELDISABLE_10, TPCHANNELDISABLE_11,
    TPCHANNELDISABLE_12, TPCHANNELDISABLE_13, TPCHANNELDISABLE_14,
    TPCHANNELDISABLE_15, TPCHANNELDISABLE_16, TPCHANNELDISABLE_17,
    TPCHANNELDISABLE_18, TPCHANNELDISABLE_19, TPCHANNELDISABLE_20,
    TPCHANNELDISABLE_21, TPCHANNELDISABLE_22, TPCHANNELDISABLE_23,
    TPCHANNELDISABLE_24, TPCHANNELDISABLE_25, TPCHANNELDISABLE_26,
    TPCHANNELDISABLE_27, TPCHANNELDISABLE_28, TPCHANNELDISABLE_29,
    TPCHANNELDISABLE_30, TPCHANNELDISABLE_31, TPCHANNELDISABLE_32,
    TPCHANNELDISABLE_33, TPCHANNELDISABLE_34, TPCHANNELDISABLE_35,
    TPCHANNELDISABLE_36, TPCHANNELDISABLE_37, TPCHANNELDISABLE_38,
    TPCHANNELDISABLE_39, TPCHANNELDISABLE_40, TPCHANNELDISABLE_41,
    TPCHANNELDISABLE_42, TPCHANNELDISABLE_43, TPCHANNELDISABLE_44,
    TPCHANNELDISABLE_45, TPCHANNELDISABLE_46, TPCHANNELDISABLE_47,
    TPCHANNELDISABLE_48, TPCHANNELDISABLE_49, TPCHANNELDISABLE_50,
    TPCHANNELDISABLE_51, TPCHANNELDISABLE_52, TPCHANNELDISABLE_53,
    TPCHANNELDISABLE_54, TPCHANNELDISABLE_55, TPCHANNELDISABLE_56,
    TPCHANNELDISABLE_57, TPCHANNELDISABLE_58, TPCHANNELDISABLE_59,
    TPCHANNELDISABLE_60, TPCHANNELDISABLE_61, TPCHANNELDISABLE_62,
    TPCHANNELDISABLE_63, TPCHANNELDISABLE_64, TPCHANNELDISABLE_65,
    TPCHANNELDISABLE_66, TPCHANNELDISABLE_67, TPCHANNELDISABLE_68,
    TPCHANNELDISABLE_69, TPCHANNELDISABLE_70, TPCHANNELDISABLE_71,
    TPCHANNELDISABLE_72, TPCHANNELDISABLE_73, TPCHANNELDISABLE_74,
    TPCHANNELDISABLE_75, TPCHANNELDISABLE_76, TPCHANNELDISABLE_77,
    TPCHANNELDISABLE_78, TPCHANNELDISABLE_79, TPCHANNELDISABLE_80,
    TPCHANNELDISABLE_81, TPCHANNELDISABLE_82, TPCHANNELDISABLE_83,
    TPCHANNELDISABLE_84, TPCHANNELDISABLE_85, TPCHANNELDISABLE_86,
    TPCHANNELDISABLE_87,
};
BUILD_ASSERT(sizeof(iqs9151_rxtx_map) == IQS9151_MAP_SIZE);
BUILD_ASSERT(sizeof(iqs9151_channel_disable) == IQS9151_DISABLE_SIZE);
static const uint8_t iqs9151_snap_enable[] = {
    SNAPCHANNELENABLE_0,  SNAPCHANNELENABLE_1,  SNAPCHANNELENABLE_2,
    SNAPCHANNELENABLE_3,  SNAPCHANNELENABLE_4,  SNAPCHANNELENABLE_5,
    SNAPCHANNELENABLE_6,  SNAPCHANNELENABLE_7,  SNAPCHANNELENABLE_8,
    SNAPCHANNELENABLE_9,  SNAPCHANNELENABLE_10, SNAPCHANNELENABLE_11,
    SNAPCHANNELENABLE_12, SNAPCHANNELENABLE_13, SNAPCHANNELENABLE_14,
    SNAPCHANNELENABLE_15, SNAPCHANNELENABLE_16, SNAPCHANNELENABLE_17,
    SNAPCHANNELENABLE_18, SNAPCHANNELENABLE_19, SNAPCHANNELENABLE_20,
    SNAPCHANNELENABLE_21, SNAPCHANNELENABLE_22, SNAPCHANNELENABLE_23,
    SNAPCHANNELENABLE_24, SNAPCHANNELENABLE_25, SNAPCHANNELENABLE_26,
    SNAPCHANNELENABLE_27, SNAPCHANNELENABLE_28, SNAPCHANNELENABLE_29,
    SNAPCHANNELENABLE_30, SNAPCHANNELENABLE_31, SNAPCHANNELENABLE_32,
    SNAPCHANNELENABLE_33, SNAPCHANNELENABLE_34, SNAPCHANNELENABLE_35,
    SNAPCHANNELENABLE_36, SNAPCHANNELENABLE_37, SNAPCHANNELENABLE_38,
    SNAPCHANNELENABLE_39, SNAPCHANNELENABLE_40, SNAPCHANNELENABLE_41,
    SNAPCHANNELENABLE_42, SNAPCHANNELENABLE_43, SNAPCHANNELENABLE_44,
    SNAPCHANNELENABLE_45, SNAPCHANNELENABLE_46, SNAPCHANNELENABLE_47,
    SNAPCHANNELENABLE_48, SNAPCHANNELENABLE_49, SNAPCHANNELENABLE_50,
    SNAPCHANNELENABLE_51, SNAPCHANNELENABLE_52, SNAPCHANNELENABLE_53,
    SNAPCHANNELENABLE_54, SNAPCHANNELENABLE_55, SNAPCHANNELENABLE_56,
    SNAPCHANNELENABLE_57, SNAPCHANNELENABLE_58, SNAPCHANNELENABLE_59,
    SNAPCHANNELENABLE_60, SNAPCHANNELENABLE_61, SNAPCHANNELENABLE_62,
    SNAPCHANNELENABLE_63, SNAPCHANNELENABLE_64, SNAPCHANNELENABLE_65,
    SNAPCHANNELENABLE_66, SNAPCHANNELENABLE_67, SNAPCHANNELENABLE_68,
    SNAPCHANNELENABLE_69, SNAPCHANNELENABLE_70, SNAPCHANNELENABLE_71,
    SNAPCHANNELENABLE_72, SNAPCHANNELENABLE_73, SNAPCHANNELENABLE_74,
    SNAPCHANNELENABLE_75, SNAPCHANNELENABLE_76, SNAPCHANNELENABLE_77,
    SNAPCHANNELENABLE_78, SNAPCHANNELENABLE_79, SNAPCHANNELENABLE_80,
    SNAPCHANNELENABLE_81, SNAPCHANNELENABLE_82, SNAPCHANNELENABLE_83,
    SNAPCHANNELENABLE_84, SNAPCHANNELENABLE_85, SNAPCHANNELENABLE_86,
    SNAPCHANNELENABLE_87,
};
static const struct iqs9151_inertia_params iqs9151_scroll_params = {
    .interval_ms = SCROLL_INERTIA_INTERVAL_MS,
    .max_duration_ms = SCROLL_INERTIA_MAX_DURATION_MS,
    .decay_num = SCROLL_INERTIA_DECAY_NUM,
    .decay_den = SCROLL_INERTIA_DECAY_DEN,
    .fp_shift = INERTIA_FP_SHIFT,
    .start_threshold = SCROLL_INERTIA_START_THRESHOLD,
    .min_velocity = SCROLL_INERTIA_MIN_VELOCITY,
    .ema_alpha = SCROLL_EMA_ALPHA,
};
static const struct iqs9151_inertia_gate_params iqs9151_scroll_gate_params = {
    .recent_window_ms = SCROLL_INERTIA_RECENT_WINDOW_MS,
    .stale_gap_ms = SCROLL_INERTIA_STALE_GAP_MS,
    .min_samples = SCROLL_INERTIA_MIN_SAMPLES,
    .min_avg_speed = SCROLL_INERTIA_MIN_AVG_SPEED,
};
static const struct iqs9151_inertia_params iqs9151_cursor_params = {
    .interval_ms = CURSOR_INERTIA_INTERVAL_MS,
    .max_duration_ms = CURSOR_INERTIA_MAX_DURATION_MS,
    .decay_num = CURSOR_INERTIA_DECAY_NUM,
    .decay_den = CURSOR_INERTIA_DECAY_DEN,
    .fp_shift = INERTIA_FP_SHIFT,
    .start_threshold = CURSOR_INERTIA_START_THRESHOLD,
    .min_velocity = CURSOR_INERTIA_MIN_VELOCITY,
    .ema_alpha = CURSOR_EMA_ALPHA,
};
static const struct iqs9151_inertia_gate_params iqs9151_cursor_gate_params = {
    .recent_window_ms = CURSOR_INERTIA_RECENT_WINDOW_MS,
    .stale_gap_ms = CURSOR_INERTIA_STALE_GAP_MS,
    .min_samples = CURSOR_INERTIA_MIN_SAMPLES,
    .min_avg_speed = CURSOR_INERTIA_MIN_AVG_SPEED,
};

/* The decay is a runtime gesture setting; the rest of the params are fixed. */
static struct iqs9151_inertia_params iqs9151_with_decay(const struct iqs9151_inertia_params *base,
                                                        uint16_t decay) {
    struct iqs9151_inertia_params params = *base;

    params.decay_num = decay;
    return params;
}

static int iqs9151_i2c_write(const struct iqs9151_config *cfg, uint16_t reg, const uint8_t *buf, size_t len) {
    uint8_t tx[2 + IQS9151_I2C_CHUNK_SIZE];

    if (len > (sizeof(tx) - 2)) {
        return -EINVAL;
    }

    sys_put_le16(reg, tx);
    memcpy(&tx[2], buf, len);
    return i2c_write_dt(&cfg->i2c, tx, len + 2);
}

static int iqs9151_i2c_read(const struct iqs9151_config *cfg, uint16_t reg, uint8_t *buf, size_t len) {
    uint8_t addr_buf[2];

    sys_put_le16(reg, addr_buf);
    return i2c_write_read_dt(&cfg->i2c, addr_buf, sizeof(addr_buf), buf, len);
}

static int iqs9151_write_u16(const struct iqs9151_config *cfg, uint16_t reg, uint16_t value) {
    uint8_t buf[2];

    sys_put_le16(value, buf);
    return iqs9151_i2c_write(cfg, reg, buf, sizeof(buf));
}

static int iqs9151_read_u16(const struct iqs9151_config *cfg, uint16_t reg, uint16_t *value) {
    uint8_t buf[2];
    int ret = iqs9151_i2c_read(cfg, reg, buf, sizeof(buf));

    if (ret != 0) {
        return ret;
    }

    *value = sys_get_le16(buf);
    return 0;
}

static int iqs9151_update_bits_u16(const struct iqs9151_config *cfg, uint16_t reg,
                                   uint16_t mask, uint16_t value) {
    uint16_t current;
    int ret = iqs9151_read_u16(cfg, reg, &current);

    if (ret != 0) {
        return ret;
    }

    current = (uint16_t)((current & ~mask) | (value & mask));
    return iqs9151_write_u16(cfg, reg, current);
}

static void iqs9151_wait_for_ready(const struct device *dev, uint16_t timeout_ms) {
    const struct iqs9151_config *cfg = dev->config;
    uint16_t elapsed = 0;

    while (!gpio_pin_get_dt(&cfg->irq_gpio) && elapsed < timeout_ms) {
        k_sleep(K_MSEC(1));
        elapsed++;
    }

    if (elapsed >= timeout_ms) {
        LOG_WRN("RDY timeout after %dms", timeout_ms);
    }
    LOG_DBG("IRQGPIO=%d,TIME=%dms", gpio_pin_get_dt(&cfg->irq_gpio), elapsed);
}

static int iqs9151_write_chunks(const struct device *dev, const struct iqs9151_config *cfg
                                    , uint16_t start_reg, const uint8_t *buf, size_t len) {
    size_t offset = 0U;

    while (offset < len) {
        const size_t chunk_len = MIN(IQS9151_I2C_CHUNK_SIZE, len - offset);
        
        iqs9151_wait_for_ready(dev, 200);

        const int ret = iqs9151_i2c_write(cfg, start_reg + offset, buf + offset, chunk_len);
        if (ret != 0) {
            return ret;
        }
        offset += chunk_len;
    }
    return 0;
}

static int iqs9151_check_product_number(const struct device *dev) {
    const struct iqs9151_config *cfg = dev->config;
    uint8_t product[2];
    int ret;
    
    ret = iqs9151_i2c_read(cfg, IQS9151_ADDR_PRODUCT_NUMBER, product, sizeof(product));
    if (ret != 0) {
        return ret;
    }

    uint16_t product_num = sys_get_le16(product);
    if (ret == 0 && product_num != IQS9151_PRODUCT_NUMBER) {
        LOG_ERR("unexpected product number 0x%04x", product_num);
        return -ENODEV;
    }

    LOG_DBG("product number 0x%04x", product_num);
    return ret;
}

static void iqs9151_parse_frame(const uint8_t *raw, struct iqs9151_frame *frame) {
    frame->rel_x = (int16_t)sys_get_le16(&raw[0]);
    frame->rel_y = (int16_t)sys_get_le16(&raw[2]);
    frame->info_flags = sys_get_le16(&raw[12]);
    frame->trackpad_flags = sys_get_le16(&raw[14]);
    frame->finger_count =
        (uint8_t)(frame->trackpad_flags & IQS9151_TP_FINGER_COUNT_MASK);
    frame->finger1_x = sys_get_le16(&raw[16]);
    frame->finger1_y = sys_get_le16(&raw[18]);
    frame->finger2_x = sys_get_le16(&raw[24]);
    frame->finger2_y = sys_get_le16(&raw[26]);
}

static bool iqs9151_finger1_valid(const struct iqs9151_frame *frame) {
    const bool finger1_confident =
        (frame->trackpad_flags & IQS9151_TP_FINGER1_CONFIDENCE) != 0U;
    const bool finger1_coord_valid =
        (frame->finger1_x != UINT16_MAX) && (frame->finger1_y != UINT16_MAX);

    return finger1_confident && finger1_coord_valid;
}

static bool iqs9151_finger2_valid(const struct iqs9151_frame *frame) {
    const bool finger2_confident =
        (frame->trackpad_flags & IQS9151_TP_FINGER2_CONFIDENCE) != 0U;
    const bool finger2_coord_valid =
        (frame->finger2_x != UINT16_MAX) && (frame->finger2_y != UINT16_MAX);

    return finger2_confident && finger2_coord_valid;
}

static void iqs9151_update_prev_frame(struct iqs9151_data *data,
                                      const struct iqs9151_frame *frame,
                                      const struct iqs9151_frame *prev_frame) {
    data->prev_frame = *frame;

    if (frame->finger_count == 0U) {
        data->prev_frame.finger1_x = 0;
        data->prev_frame.finger1_y = 0;
        data->prev_frame.finger2_x = 0;
        data->prev_frame.finger2_y = 0;
        return;
    }

    if (!iqs9151_finger1_valid(frame)) {
        data->prev_frame.finger1_x = prev_frame->finger1_x;
        data->prev_frame.finger1_y = prev_frame->finger1_y;
    }

    if (frame->finger_count < 2U) {
        data->prev_frame.finger2_x = 0;
        data->prev_frame.finger2_y = 0;
        return;
    }

    if (!iqs9151_finger2_valid(frame)) {
        data->prev_frame.finger2_x = prev_frame->finger2_x;
        data->prev_frame.finger2_y = prev_frame->finger2_y;
    }
}

static int32_t iqs9151_abs32(int32_t value) {
    return (value < 0) ? -value : value;
}

static void iqs9151_ema_reset(int32_t *ema_x_fp, int32_t *ema_y_fp) {
    *ema_x_fp = 0;
    *ema_y_fp = 0;
}

static void iqs9151_ema_update(int32_t *ema_x_fp, int32_t *ema_y_fp,
                               int16_t sample_x, int16_t sample_y, uint16_t alpha) {
    const int32_t sample_x_fp = ((int32_t)sample_x) << EMA_FP_SHIFT;
    const int32_t sample_y_fp = ((int32_t)sample_y) << EMA_FP_SHIFT;
    const int32_t inv_alpha = (int32_t)(EMA_ALPHA_DEN - alpha);

    *ema_x_fp =
        ((*ema_x_fp * (int32_t)alpha) + (sample_x_fp * inv_alpha)) >> EMA_FP_SHIFT;
    *ema_y_fp =
        ((*ema_y_fp * (int32_t)alpha) + (sample_y_fp * inv_alpha)) >> EMA_FP_SHIFT;
}

static void iqs9151_inertia_cancel(struct iqs9151_inertia_state *state,
                                   struct k_work_delayable *work) {
    iqs9151_inertia_state_reset(state);
    k_work_cancel_delayable(work);
}

static void iqs9151_release_hold(struct iqs9151_data *data, const struct device *dev) {
    if (data->hold_button == 0U) {
        return;
    }

    iqs9151_report_key_event(dev, data->hold_button, false, true, K_NO_WAIT);
    data->hold_button = 0U;
}

static void iqs9151_clear_one_finger_click_pending(struct iqs9151_data *data) {
    data->one_finger_click_pending = false;
    data->one_finger_click_pending_ms = 0;
}

static void iqs9151_clear_two_finger_click_pending(struct iqs9151_data *data) {
    data->two_finger_click_pending = false;
    data->two_finger_click_pending_ms = 0;
}

static void iqs9151_clear_three_finger_click_pending(struct iqs9151_data *data) {
    data->three_finger_click_pending = false;
    data->three_finger_click_pending_ms = 0;
}

static void iqs9151_reset_finger_history(struct iqs9151_data *data) {
    memset(data->finger_history, 0, sizeof(data->finger_history));
    data->finger_history_head = 0U;
    data->finger_history_count = 0U;
}

static void iqs9151_push_finger_history(struct iqs9151_data *data,
                                        uint8_t finger_count,
                                        int64_t now_ms) {
    struct iqs9151_finger_history_entry *entry =
        &data->finger_history[data->finger_history_head];

    entry->ms = now_ms;
    entry->finger_count = finger_count;

    data->finger_history_head =
        (uint8_t)((data->finger_history_head + 1U) % IQS9151_FINGER_HISTORY_SIZE);
    if (data->finger_history_count < IQS9151_FINGER_HISTORY_SIZE) {
        data->finger_history_count++;
    }
}

static bool iqs9151_has_recent_finger_count(const struct iqs9151_data *data,
                                            uint8_t finger_count,
                                            int64_t now_ms,
                                            int32_t window_ms) {
    for (uint8_t i = 0U; i < data->finger_history_count; i++) {
        const uint8_t idx =
            (uint8_t)((data->finger_history_head + IQS9151_FINGER_HISTORY_SIZE - 1U - i) %
                      IQS9151_FINGER_HISTORY_SIZE);
        const struct iqs9151_finger_history_entry *entry = &data->finger_history[idx];
        const int64_t elapsed_ms = now_ms - entry->ms;

        if (elapsed_ms > window_ms) {
            break;
        }
        if (entry->finger_count == finger_count) {
            return true;
        }
    }

    return false;
}

static bool iqs9151_try_tap_hold_emit(struct iqs9151_data *data,
                                      const struct device *dev) {
    if (data->hold_button == 0U) {
        return true;
    }

    /*
     * Hold is latched until another Tap/Hold condition is recognized.
     * In that case, release the current hold and suppress the new event.
     */
    iqs9151_release_hold(data, dev);
    return false;
}

static bool iqs9151_emit_click(struct iqs9151_data *data,
                               const struct device *dev,
                               uint16_t button) {
    if (!iqs9151_try_tap_hold_emit(data, dev)) {
        return false;
    }

    iqs9151_report_key_event(dev, button, true, true, K_FOREVER);
    iqs9151_report_key_event(dev, button, false, true, K_FOREVER);
    return true;
}

static bool iqs9151_emit_hold_press(struct iqs9151_data *data,
                                    const struct device *dev,
                                    uint16_t button) {
    if (!iqs9151_try_tap_hold_emit(data, dev)) {
        return false;
    }

    iqs9151_report_key_event(dev, button, true, true, K_FOREVER);
    data->hold_button = button;
    return true;
}

static bool iqs9151_get_finger1_xy(const struct iqs9151_frame *frame,
                                   const struct iqs9151_frame *prev_frame,
                                   uint16_t *x, uint16_t *y) {
    if (iqs9151_finger1_valid(frame)) {
        *x = frame->finger1_x;
        *y = frame->finger1_y;
        return true;
    }

    if (iqs9151_finger1_valid(prev_frame)) {
        *x = prev_frame->finger1_x;
        *y = prev_frame->finger1_y;
        return true;
    }

    return false;
}

static bool iqs9151_get_finger2_xy(const struct iqs9151_frame *frame,
                                   const struct iqs9151_frame *prev_frame,
                                   uint16_t *x, uint16_t *y) {
    if (iqs9151_finger2_valid(frame)) {
        *x = frame->finger2_x;
        *y = frame->finger2_y;
        return true;
    }

    if (iqs9151_finger2_valid(prev_frame)) {
        *x = prev_frame->finger2_x;
        *y = prev_frame->finger2_y;
        return true;
    }

    return false;
}

#ifdef CONFIG_INPUT_IQS9151_EDGE_GESTURES
static const uint16_t iqs9151_edge_keys[IQS9151_EDGE_ZONE_COUNT] = {
    IQS9151_EDGE_KEY_LEFT,
    IQS9151_EDGE_KEY_RIGHT,
    IQS9151_EDGE_KEY_TOP,
    IQS9151_EDGE_KEY_BOTTOM,
};

static const uint16_t iqs9151_edge_swipe_keys[IQS9151_EDGE_ZONE_COUNT] = {
    IQS9151_EDGE_KEY_SWIPE_LEFT,
    IQS9151_EDGE_KEY_SWIPE_RIGHT,
    IQS9151_EDGE_KEY_SWIPE_TOP,
    IQS9151_EDGE_KEY_SWIPE_BOTTOM,
};

static void iqs9151_edge_flush(const struct device *dev, struct iqs9151_edge_gesture *gesture) {
    if (gesture->pending_x != 0 || gesture->pending_y != 0) {
        iqs9151_report_rel_event(dev, INPUT_REL_X, gesture->pending_x, false, K_NO_WAIT);
        iqs9151_report_rel_event(dev, INPUT_REL_Y, gesture->pending_y, true, K_NO_WAIT);
    }
    gesture->pending_x = 0;
    gesture->pending_y = 0;
}

static void iqs9151_edge_end(struct iqs9151_data *data) {
    struct iqs9151_edge_gesture *gesture = &data->edge_gesture;

    if (gesture->state == IQS9151_EDGE_STATE_ACTIVE) {
        iqs9151_report_key_event(data->dev, iqs9151_edge_keys[gesture->edge - 1], false, true,
                                 K_FOREVER);
        /* Inertia after the gesture would move the cursor. */
        gesture->cancel_inertia = true;
    }
    if (gesture->state == IQS9151_EDGE_STATE_SWIPE) {
        gesture->cancel_inertia = true;
    }
    gesture->state = IQS9151_EDGE_STATE_IDLE;
    gesture->swipe_sent = false;
    gesture->edge = IQS9151_EDGE_NONE;
    gesture->pending_x = 0;
    gesture->pending_y = 0;
}

/* Sends the swipe key once the touch has moved inward by the swipe distance. */
static void iqs9151_edge_swipe_check(struct iqs9151_data *data, int32_t dx, int32_t dy) {
    struct iqs9151_edge_gesture *gesture = &data->edge_gesture;

    if (gesture->swipe_sent ||
        iqs9151_edge_inward(gesture->edge, dx, dy) < (int32_t)data->edge_config.swipe_distance) {
        return;
    }

    const uint16_t key = iqs9151_edge_swipe_keys[gesture->edge - 1];

    iqs9151_report_key_event(data->dev, key, true, true, K_FOREVER);
    iqs9151_report_key_event(data->dev, key, false, true, K_FOREVER);
    gesture->swipe_sent = true;
}

/* Returns true when this frame's cursor movement must not be reported as usual. */
static bool iqs9151_edge_update(struct iqs9151_data *data, const struct iqs9151_frame *frame,
                                const struct iqs9151_frame *prev_frame, bool cursor_moving) {
    struct iqs9151_edge_gesture *gesture = &data->edge_gesture;
    uint16_t x = 0U;
    uint16_t y = 0U;

    if (frame->finger_count != 1U) {
        iqs9151_edge_end(data);
        return false;
    }
    if (!iqs9151_get_finger1_xy(frame, prev_frame, &x, &y)) {
        return gesture->state == IQS9151_EDGE_STATE_CANDIDATE ||
               gesture->state == IQS9151_EDGE_STATE_SWIPE;
    }

    if (prev_frame->finger_count == 0U) {
        iqs9151_edge_end(data);
        /*
         * An empty movement marks the touch, so the edge processor stops the
         * inertia of the last edge scroll even before the finger moves.
         */
        iqs9151_report_rel_event(data->dev, INPUT_REL_X, 0, true, K_NO_WAIT);
        /* A held button is a drag, which edges never interrupt. */
        if (data->hold_button == 0U) {
            gesture->edge = iqs9151_edge_zone_at(x, y, &data->edge_bounds,
                                                 &data->edge_config);
        }
        if (gesture->edge != IQS9151_EDGE_NONE) {
            gesture->state = IQS9151_EDGE_STATE_CANDIDATE;
            gesture->start_x = x;
            gesture->start_y = y;
        }
    }

    const int32_t dx = (int32_t)x - (int32_t)gesture->start_x;
    const int32_t dy = (int32_t)y - (int32_t)gesture->start_y;

    if (gesture->state == IQS9151_EDGE_STATE_SWIPE) {
        iqs9151_edge_swipe_check(data, dx, dy);
        return true;
    }
    if (gesture->state != IQS9151_EDGE_STATE_CANDIDATE) {
        return false;
    }

    if (cursor_moving) {
        gesture->pending_x += frame->rel_x;
        gesture->pending_y += frame->rel_y;
    }

    const struct iqs9151_edge_zone *zone = &data->edge_config.zones[gesture->edge - 1];
    const bool vertical = iqs9151_edge_is_vertical(gesture->edge);
    const uint16_t along_move = vertical ? data->edge_config.start_move_sides
                                         : data->edge_config.start_move_ends;
    const uint16_t across_move = vertical ? data->edge_config.start_move_ends
                                          : data->edge_config.start_move_sides;

    const bool slides = iqs9151_edge_movement_matches(gesture->edge, dx, dy, along_move);

    if (slides && zone->enabled) {
        iqs9151_report_key_event(data->dev, iqs9151_edge_keys[gesture->edge - 1], true, true,
                                 K_FOREVER);
        iqs9151_edge_flush(data->dev, gesture);
        gesture->state = IQS9151_EDGE_STATE_ACTIVE;
    } else if (zone->swipe && !slides &&
               iqs9151_edge_movement_rejects(gesture->edge, dx, dy, across_move) &&
               iqs9151_edge_inward(gesture->edge, dx, dy) > 0) {
        /* Inward from a swipe edge: drop the held movement and wait for the distance. */
        gesture->pending_x = 0;
        gesture->pending_y = 0;
        gesture->state = IQS9151_EDGE_STATE_SWIPE;
        iqs9151_edge_swipe_check(data, dx, dy);
    } else if (slides || iqs9151_edge_movement_rejects(gesture->edge, dx, dy, across_move)) {
        if (data->gesture.pointer_enable) {
            iqs9151_edge_flush(data->dev, gesture);
        } else {
            gesture->pending_x = 0;
            gesture->pending_y = 0;
        }
        gesture->state = IQS9151_EDGE_STATE_PASSED;
    }
    return true;
}
#endif

#ifdef CONFIG_INPUT_IQS9151_CIRCLE_SCROLL
static void iqs9151_circle_end(struct iqs9151_data *data) {
    if (data->circle.active) {
        iqs9151_report_key_event(data->dev, IQS9151_EDGE_KEY_CIRCLE, false, true, K_FOREVER);
        data->circle_cancel_inertia = true;
    }
    iqs9151_circle_reset(&data->circle);
    data->circle_remainder = 0;
}

/* Returns true while the touch is a circle, so its movement is not the cursor's. */
static bool iqs9151_circle_frame(struct iqs9151_data *data, const struct iqs9151_frame *frame,
                                 const struct iqs9151_frame *prev_frame) {
    uint16_t x;
    uint16_t y;

    if (frame->finger_count != 1U || prev_frame->finger_count == 0U) {
        iqs9151_circle_end(data);
    }
    if (frame->finger_count != 1U) {
        return false;
    }

    bool other_gesture = !data->gesture.circle_enable || data->hold_button != 0U;
#ifdef CONFIG_INPUT_IQS9151_EDGE_GESTURES
    other_gesture = other_gesture || (data->edge_gesture.state != IQS9151_EDGE_STATE_IDLE &&
                                      data->edge_gesture.state != IQS9151_EDGE_STATE_PASSED);
#endif
    if (!data->circle.active && other_gesture) {
        iqs9151_circle_reset(&data->circle);
        return false;
    }
    if (!iqs9151_get_finger1_xy(frame, prev_frame, &x, &y)) {
        return data->circle.active;
    }

    bool started;
    const int32_t turned =
        iqs9151_circle_update(&data->circle, x, y, CONFIG_INPUT_IQS9151_CIRCLE_SAMPLE_DISTANCE,
                              (int32_t)data->gesture.circle_start_deg * 10,
                              data->gesture.circle_roundness, (uint32_t)k_uptime_get(),
                              data->gesture.circle_max_ms, &started);

    if (started) {
        iqs9151_report_key_event(data->dev, IQS9151_EDGE_KEY_CIRCLE, true, true, K_FOREVER);
    }
    if (!data->circle.active) {
        return false;
    }

    data->circle_remainder += turned;
    const int32_t degrees = data->circle_remainder / 10;
    if (degrees != 0) {
        data->circle_remainder -= degrees * 10;
        iqs9151_report_rel_event(data->dev, INPUT_REL_Y,
                                 (int16_t)CLAMP(degrees, INT16_MIN, INT16_MAX), true, K_NO_WAIT);
    }
    return true;
}
#endif

static int32_t iqs9151_two_finger_distance(uint16_t x1, uint16_t y1,
                                           uint16_t x2, uint16_t y2) {
    const int32_t dx = (int32_t)x1 - (int32_t)x2;
    const int32_t dy = (int32_t)y1 - (int32_t)y2;

    return iqs9151_abs32(dx) + iqs9151_abs32(dy);
}

static void iqs9151_one_finger_reset(struct iqs9151_one_finger_state *state) {
    state->active = false;
    state->hold_sent = false;
    state->tap_candidate = false;
    state->hold_candidate = false;
    state->tapdrag_second_touch = false;
    state->down_ms = 0;
    state->dx = 0;
    state->dy = 0;
    state->last_x = 0;
    state->last_y = 0;
}

static void iqs9151_two_finger_reset(struct iqs9151_two_finger_state *state) {
    state->active = false;
    state->hold_sent = false;
    state->tap_candidate = false;
    state->hold_candidate = false;
    state->tapdrag_second_touch = false;
    state->release_pending = false;
    state->down_ms = 0;
    state->release_pending_ms = 0;
    state->centroid_dx = 0;
    state->centroid_dy = 0;
    state->distance_delta = 0;
    state->centroid_last_x = 0;
    state->centroid_last_y = 0;
    state->distance_last = 0;
    state->pinch_wheel_remainder = 0;
    state->mode = IQS9151_2F_MODE_NONE;
}

static void iqs9151_two_finger_result_reset(struct iqs9151_two_finger_result *result) {
    memset(result, 0, sizeof(*result));
}

static bool iqs9151_one_finger_update(struct iqs9151_data *data,
                                      const struct iqs9151_frame *frame,
                                      const struct iqs9151_frame *prev_frame,
                                      const struct device *dev) {
    struct iqs9151_one_finger_state *state = &data->one_finger;
    const bool one_now = frame->finger_count == 1U;
    const int64_t now_ms = k_uptime_get();
    uint16_t x = 0U;
    uint16_t y = 0U;
    const bool have_xy = one_now && iqs9151_get_finger1_xy(frame, prev_frame, &x, &y);
    bool released_from_hold = false;
    bool tap_detected = false;
    bool tap_emitted = false;

    if (!state->active && one_now) {
        bool tapdrag_second_touch = false;

        if (!have_xy) {
            return false;
        }
        if (data->one_finger_click_pending) {
            const int64_t armed_elapsed_ms =
                now_ms - data->one_finger_click_pending_ms;

            tapdrag_second_touch = (armed_elapsed_ms >= 0) &&
                                   (armed_elapsed_ms <= data->gesture.one_finger_tapdrag_gap_ms);
            if (!tapdrag_second_touch && data->hold_button == INPUT_BTN_0) {
                iqs9151_release_hold(data, dev);
            }
            iqs9151_clear_one_finger_click_pending(data);
            (void)k_work_cancel_delayable(&data->one_finger_click_work);
        }
        state->active = true;
        state->hold_sent = tapdrag_second_touch;
        state->tap_candidate = !tapdrag_second_touch &&
            ((prev_frame->finger_count == 0U) ||
             iqs9151_has_recent_finger_count(data, 0U, now_ms, IQS9151_TAP_REENTRY_WINDOW_MS));
        state->hold_candidate = tapdrag_second_touch;
        state->tapdrag_second_touch = tapdrag_second_touch;
        state->down_ms = now_ms;
        state->dx = 0;
        state->dy = 0;
        state->last_x = x;
        state->last_y = y;
    }

    if (!state->active) {
        return false;
    }

    if (one_now) {
        const int64_t elapsed_ms = now_ms - state->down_ms;

        if (have_xy) {
            const int32_t step_x = (int32_t)x - (int32_t)state->last_x;
            const int32_t step_y = (int32_t)y - (int32_t)state->last_y;
            state->dx += step_x;
            state->dy += step_y;
            state->last_x = x;
            state->last_y = y;
        }

        if (state->tap_candidate &&
            (elapsed_ms > data->gesture.one_finger_tap_max_ms ||
             iqs9151_abs32(state->dx) > data->gesture.one_finger_tap_move ||
             iqs9151_abs32(state->dy) > data->gesture.one_finger_tap_move)) {
            state->tap_candidate = false;
        }
        if (state->tapdrag_second_touch && state->hold_candidate &&
            (elapsed_ms > data->gesture.one_finger_tap_max_ms ||
             iqs9151_abs32(state->dx) > data->gesture.one_finger_tap_move ||
             iqs9151_abs32(state->dy) > data->gesture.one_finger_tap_move)) {
            state->hold_candidate = false;
        }
        return false;
    }

    if (state->tapdrag_second_touch) {
        const int64_t elapsed_ms = now_ms - state->down_ms;
        const bool second_tap_detected =
            (frame->finger_count == 0U) &&
            state->hold_candidate &&
            elapsed_ms <= data->gesture.one_finger_tap_max_ms &&
            iqs9151_abs32(state->dx) <= data->gesture.one_finger_tap_move &&
            iqs9151_abs32(state->dy) <= data->gesture.one_finger_tap_move;

        released_from_hold = state->hold_sent;
        if (state->hold_sent) {
            iqs9151_release_hold(data, dev);
        }
        if (second_tap_detected &&
            data->gesture.one_finger_tap_enable) {
            (void)iqs9151_emit_click(data, dev, INPUT_BTN_0);
        }
        iqs9151_one_finger_reset(state);
        return released_from_hold;
    }

    if (frame->finger_count == 0U && state->tap_candidate) {
        const int64_t elapsed_ms = now_ms - state->down_ms;

        if (elapsed_ms <= data->gesture.one_finger_tap_max_ms &&
            iqs9151_abs32(state->dx) <= data->gesture.one_finger_tap_move &&
            iqs9151_abs32(state->dy) <= data->gesture.one_finger_tap_move) {
            tap_detected = true;
            if (data->gesture.one_finger_tapdrag_enable) {
                tap_emitted = iqs9151_emit_hold_press(data, dev, INPUT_BTN_0);
            } else if (data->gesture.one_finger_tap_enable) {
                tap_emitted = iqs9151_emit_click(data, dev, INPUT_BTN_0);
            } else {
                tap_emitted = true;
            }
        }
    }

    if (tap_detected &&
        tap_emitted &&
        data->gesture.one_finger_tapdrag_enable) {
        data->one_finger_click_pending = true;
        data->one_finger_click_pending_ms = now_ms;
        k_work_reschedule(&data->one_finger_click_work,
                          K_MSEC(data->gesture.one_finger_tapdrag_gap_ms));
    } else if (frame->finger_count != 0U) {
        iqs9151_clear_one_finger_click_pending(data);
        (void)k_work_cancel_delayable(&data->one_finger_click_work);
    }

    iqs9151_one_finger_reset(state);
    return released_from_hold;
}

static void iqs9151_two_finger_update(struct iqs9151_data *data,
                                      const struct iqs9151_frame *frame,
                                      const struct iqs9151_frame *prev_frame,
                                      const struct device *dev,
                                      struct iqs9151_two_finger_result *result) {
    struct iqs9151_two_finger_state *state = &data->two_finger;
    const bool two_now = frame->finger_count == 2U;
    const bool one_lead_tap_candidate = data->two_finger_one_lead_valid;
    const int64_t now_ms = k_uptime_get();
    uint16_t f1x = 0U;
    uint16_t f1y = 0U;
    uint16_t f2x = 0U;
    uint16_t f2y = 0U;
    const bool have_xy = two_now &&
        iqs9151_get_finger1_xy(frame, prev_frame, &f1x, &f1y) &&
        iqs9151_get_finger2_xy(frame, prev_frame, &f2x, &f2y);
    bool tap_detected = false;
    bool tap_emitted = false;

    iqs9151_two_finger_result_reset(result);

    if (!state->active && two_now) {
        bool tapdrag_second_touch = false;

        if (!have_xy) {
            return;
        }
        if (data->two_finger_click_pending) {
            const int64_t armed_elapsed_ms =
                now_ms - data->two_finger_click_pending_ms;

            tapdrag_second_touch = (armed_elapsed_ms >= 0) &&
                                   (armed_elapsed_ms <= TWO_FINGER_CLICK_HOLD_MAX_MS);
            if (!tapdrag_second_touch && data->hold_button == INPUT_BTN_1) {
                iqs9151_release_hold(data, dev);
            }
            iqs9151_clear_two_finger_click_pending(data);
            (void)k_work_cancel_delayable(&data->two_finger_click_work);
        }
        state->active = true;
        state->hold_sent = tapdrag_second_touch;
        state->tap_candidate = !tapdrag_second_touch &&
            ((prev_frame->finger_count == 0U) ||
             iqs9151_has_recent_finger_count(data, 0U, now_ms, IQS9151_TAP_REENTRY_WINDOW_MS) ||
             one_lead_tap_candidate);
        state->hold_candidate = tapdrag_second_touch;
        state->tapdrag_second_touch = tapdrag_second_touch;
        state->release_pending = false;
        state->down_ms = now_ms;
        state->release_pending_ms = 0;
        state->centroid_dx = 0;
        state->centroid_dy = 0;
        state->distance_delta = 0;
        state->pinch_wheel_remainder = 0;
        state->mode = IQS9151_2F_MODE_NONE;
        if (have_xy) {
            state->centroid_last_x = ((int32_t)f1x + (int32_t)f2x) / 2;
            state->centroid_last_y = ((int32_t)f1y + (int32_t)f2y) / 2;
            state->distance_last = iqs9151_two_finger_distance(f1x, f1y, f2x, f2y);
        }
    }

    if (!state->active) {
        data->two_finger_one_lead_valid = false;
        return;
    }

    data->two_finger_one_lead_valid = false;

    if (two_now) {
        const int64_t elapsed_ms = now_ms - state->down_ms;
        int32_t step_x = 0;
        int32_t step_y = 0;
        int32_t step_dist = 0;

        if (state->release_pending) {
            state->release_pending = false;
            state->release_pending_ms = 0;
        }

        if (have_xy) {
            const int32_t center_x = ((int32_t)f1x + (int32_t)f2x) / 2;
            const int32_t center_y = ((int32_t)f1y + (int32_t)f2y) / 2;
            const int32_t distance = iqs9151_two_finger_distance(f1x, f1y, f2x, f2y);

            step_x = center_x - state->centroid_last_x;
            step_y = center_y - state->centroid_last_y;
            step_dist = distance - state->distance_last;

            state->centroid_last_x = center_x;
            state->centroid_last_y = center_y;
            state->distance_last = distance;
            state->centroid_dx += step_x;
            state->centroid_dy += step_y;
            state->distance_delta += step_dist;
        }

        if (state->tap_candidate &&
            (elapsed_ms > data->gesture.two_finger_tap_max_ms ||
             iqs9151_abs32(state->centroid_dx) > data->gesture.two_finger_tap_move ||
             iqs9151_abs32(state->centroid_dy) > data->gesture.two_finger_tap_move ||
             iqs9151_abs32(state->distance_delta) > data->gesture.two_finger_tap_move)) {
            state->tap_candidate = false;
        }
        if (state->tapdrag_second_touch && state->hold_candidate &&
            (elapsed_ms > data->gesture.two_finger_tap_max_ms ||
             iqs9151_abs32(state->centroid_dx) > data->gesture.two_finger_tap_move ||
             iqs9151_abs32(state->centroid_dy) > data->gesture.two_finger_tap_move ||
             iqs9151_abs32(state->distance_delta) > data->gesture.two_finger_tap_move)) {
            state->hold_candidate = false;
        }
        if (state->tapdrag_second_touch) {
            return;
        }

        if (state->mode == IQS9151_2F_MODE_NONE) {
            const int32_t abs_center =
                MAX(iqs9151_abs32(state->centroid_dx), iqs9151_abs32(state->centroid_dy));
            const int32_t abs_dist = iqs9151_abs32(state->distance_delta);
            const bool scroll_enabled = data->gesture.two_finger_scroll_enable &&
                                        (IS_ENABLED(CONFIG_INPUT_IQS9151_SCROLL_X_ENABLE) ||
                                         IS_ENABLED(CONFIG_INPUT_IQS9151_SCROLL_Y_ENABLE));

            if (scroll_enabled && abs_center >= TWO_FINGER_SCROLL_START_MOVE) {
                state->mode = IQS9151_2F_MODE_SCROLL;
                result->scroll_started = true;
                state->tap_candidate = false;
            } else if (data->gesture.pinch_mode != IQS9151_PINCH_MODE_OFF &&
                       abs_dist >= data->gesture.pinch_start &&
                       abs_dist > abs_center) {
                state->mode = IQS9151_2F_MODE_PINCH;
                result->pinch_started = true;
                state->tap_candidate = false;
            }
        }

        if (state->mode == IQS9151_2F_MODE_SCROLL) {
            result->scroll_active = true;
            if (IS_ENABLED(CONFIG_INPUT_IQS9151_SCROLL_X_ENABLE)) {
                result->scroll_x = (int16_t)CLAMP(step_x, INT16_MIN, INT16_MAX);
            }
            if (IS_ENABLED(CONFIG_INPUT_IQS9151_SCROLL_Y_ENABLE)) {
                result->scroll_y = (int16_t)CLAMP(step_y, INT16_MIN, INT16_MAX);
            }
        } else if (state->mode == IQS9151_2F_MODE_PINCH) {
            const int32_t wheel_div =
                TWO_FINGER_PINCH_WHEEL_DIV * TWO_FINGER_PINCH_WHEEL_GAIN_DEN;
            const int32_t wheel_acc =
                state->pinch_wheel_remainder +
                (step_dist * TWO_FINGER_PINCH_WHEEL_GAIN_X10);
            const int32_t wheel = wheel_acc / wheel_div;

            state->pinch_wheel_remainder =
                wheel_acc - (wheel * wheel_div);
            result->pinch_active = true;
            result->pinch_wheel = (int16_t)CLAMP(wheel, INT16_MIN, INT16_MAX);
            result->pinch_step = (int16_t)CLAMP(step_dist, INT16_MIN, INT16_MAX);
        }
        return;
    }

    if (state->mode == IQS9151_2F_MODE_SCROLL) {
        result->scroll_ended = true;
    } else if (state->mode == IQS9151_2F_MODE_PINCH) {
        result->pinch_ended = true;
    }

    if (state->tapdrag_second_touch) {
        const int64_t elapsed_ms = now_ms - state->down_ms;
        const bool second_tap_detected =
            (frame->finger_count == 0U) &&
            state->hold_candidate &&
            elapsed_ms <= data->gesture.two_finger_tap_max_ms &&
            iqs9151_abs32(state->centroid_dx) <= data->gesture.two_finger_tap_move &&
            iqs9151_abs32(state->centroid_dy) <= data->gesture.two_finger_tap_move &&
            iqs9151_abs32(state->distance_delta) <= data->gesture.two_finger_tap_move;

        if (frame->finger_count > 0U) {
            state->hold_candidate = false;
            return;
        }

        if (state->hold_sent) {
            iqs9151_release_hold(data, dev);
        }
        if (second_tap_detected &&
            data->gesture.two_finger_tap_enable) {
            (void)iqs9151_emit_click(data, dev, INPUT_BTN_1);
        }

        iqs9151_two_finger_reset(state);
        return;
    }

    if (state->release_pending) {
        const int64_t pending_ms = now_ms - state->release_pending_ms;

        if (frame->finger_count == 1U &&
            pending_ms <= TWO_FINGER_RELEASE_PENDING_MAX_MS) {
            return;
        }

        if (frame->finger_count == 0U &&
            pending_ms <= TWO_FINGER_RELEASE_PENDING_MAX_MS &&
            !state->hold_sent &&
            state->mode == IQS9151_2F_MODE_NONE &&
            state->tap_candidate) {
            tap_detected = true;
        }

        if (tap_detected) {
            if (data->gesture.two_finger_tapdrag_enable) {
                tap_emitted = iqs9151_emit_hold_press(data, dev, INPUT_BTN_1);
            } else if (data->gesture.two_finger_tap_enable) {
                tap_emitted = iqs9151_emit_click(data, dev, INPUT_BTN_1);
            } else {
                tap_emitted = true;
            }
        }
        if (tap_detected &&
            tap_emitted &&
            data->gesture.two_finger_tapdrag_enable) {
            data->two_finger_click_pending = true;
            data->two_finger_click_pending_ms = now_ms;
            k_work_reschedule(&data->two_finger_click_work,
                              K_MSEC(TWO_FINGER_CLICK_HOLD_MAX_MS));
        }

        iqs9151_two_finger_reset(state);
        return;
    }

    if (!state->hold_sent &&
        state->mode == IQS9151_2F_MODE_NONE && state->tap_candidate &&
        data->gesture.two_finger_tap_enable) {
        const int64_t elapsed_ms = now_ms - state->down_ms;

        if (frame->finger_count == 1U &&
            elapsed_ms <= data->gesture.two_finger_tap_max_ms &&
            iqs9151_abs32(state->centroid_dx) <= data->gesture.two_finger_tap_move &&
            iqs9151_abs32(state->centroid_dy) <= data->gesture.two_finger_tap_move &&
            iqs9151_abs32(state->distance_delta) <= data->gesture.two_finger_tap_move) {
            state->release_pending = true;
            state->release_pending_ms = now_ms;
            return;
        }

        if (frame->finger_count == 0U &&
            elapsed_ms <= data->gesture.two_finger_tap_max_ms &&
            iqs9151_abs32(state->centroid_dx) <= data->gesture.two_finger_tap_move &&
            iqs9151_abs32(state->centroid_dy) <= data->gesture.two_finger_tap_move &&
            iqs9151_abs32(state->distance_delta) <= data->gesture.two_finger_tap_move) {
            tap_detected = true;
        }
    }

    if (tap_detected) {
        if (data->gesture.two_finger_tapdrag_enable) {
            tap_emitted = iqs9151_emit_hold_press(data, dev, INPUT_BTN_1);
        } else if (data->gesture.two_finger_tap_enable) {
            tap_emitted = iqs9151_emit_click(data, dev, INPUT_BTN_1);
        } else {
            tap_emitted = true;
        }
    }
    if (tap_detected &&
        tap_emitted &&
        data->gesture.two_finger_tapdrag_enable) {
        data->two_finger_click_pending = true;
        data->two_finger_click_pending_ms = now_ms;
        k_work_reschedule(&data->two_finger_click_work,
                          K_MSEC(TWO_FINGER_CLICK_HOLD_MAX_MS));
    }

    iqs9151_two_finger_reset(state);
}

static void iqs9151_three_finger_reset(struct iqs9151_data *data) {
    data->three_active = false;
    data->three_hold_sent = false;
    data->three_swipe_sent = false;
    data->three_tap_candidate = false;
    data->three_hold_candidate = false;
    data->three_tapdrag_second_touch = false;
    data->three_release_pending = false;
    data->three_have_last = false;
    data->three_down_ms = 0;
    data->three_release_pending_ms = 0;
    data->three_dx = 0;
    data->three_dy = 0;
    data->three_last_x = 0;
    data->three_last_y = 0;
}

static bool iqs9151_three_finger_update(struct iqs9151_data *data,
                                        const struct iqs9151_frame *frame,
                                        const struct iqs9151_frame *prev_frame,
                                        const struct device *dev) {
    const bool finger1_valid = iqs9151_finger1_valid(frame);
    const bool one_lead_tap_candidate = data->three_finger_one_lead_valid;
    const bool two_lead_tap_candidate = data->three_finger_two_lead_valid;
    const int64_t now_ms = k_uptime_get();
    bool tap_detected = false;
    bool tap_emitted = false;

    if (!data->three_active && frame->finger_count == 3U) {
        bool tapdrag_second_touch = false;

        if (data->three_finger_click_pending) {
            const int64_t armed_elapsed_ms =
                now_ms - data->three_finger_click_pending_ms;

            tapdrag_second_touch = (armed_elapsed_ms >= 0) &&
                                   (armed_elapsed_ms <= THREE_FINGER_CLICK_HOLD_MAX_MS);
            if (!tapdrag_second_touch && data->hold_button == INPUT_BTN_2) {
                iqs9151_release_hold(data, dev);
            }
            iqs9151_clear_three_finger_click_pending(data);
            (void)k_work_cancel_delayable(&data->three_finger_click_work);
        }
        data->three_active = true;
        data->three_hold_sent = tapdrag_second_touch;
        data->three_swipe_sent = false;
        data->three_tap_candidate = !tapdrag_second_touch &&
            ((prev_frame->finger_count == 0U) ||
             iqs9151_has_recent_finger_count(data, 0U, now_ms,
                                             IQS9151_TAP_REENTRY_WINDOW_MS) ||
             one_lead_tap_candidate ||
             two_lead_tap_candidate);
        data->three_hold_candidate = tapdrag_second_touch;
        data->three_tapdrag_second_touch = tapdrag_second_touch;
        data->three_release_pending = false;
        data->three_have_last = false;
        data->three_down_ms = now_ms;
        data->three_release_pending_ms = 0;
        data->three_dx = 0;
        data->three_dy = 0;
        if (finger1_valid) {
            data->three_last_x = frame->finger1_x;
            data->three_last_y = frame->finger1_y;
            data->three_have_last = true;
        } else if (iqs9151_finger1_valid(prev_frame)) {
            data->three_last_x = prev_frame->finger1_x;
            data->three_last_y = prev_frame->finger1_y;
            data->three_have_last = true;
        }
    }

    if (!data->three_active) {
        data->three_finger_one_lead_valid = false;
        data->three_finger_two_lead_valid = false;
        return false;
    }

    data->three_finger_one_lead_valid = false;
    data->three_finger_two_lead_valid = false;

    if (frame->finger_count == 3U) {
        const int64_t elapsed = now_ms - data->three_down_ms;

        if (data->three_release_pending) {
            data->three_release_pending = false;
            data->three_release_pending_ms = 0;
        }

        if (finger1_valid) {
            if (data->three_have_last) {
                const int32_t dx = (int32_t)frame->finger1_x - (int32_t)data->three_last_x;
                const int32_t dy = (int32_t)frame->finger1_y - (int32_t)data->three_last_y;
                data->three_dx += dx;
                data->three_dy += dy;
            }
            data->three_last_x = frame->finger1_x;
            data->three_last_y = frame->finger1_y;
            data->three_have_last = true;
        }

        if (data->three_tap_candidate &&
            (elapsed > THREE_FINGER_TAP_MAX_MS ||
             iqs9151_abs32(data->three_dx) > THREE_FINGER_TAP_MOVE ||
             iqs9151_abs32(data->three_dy) > THREE_FINGER_TAP_MOVE)) {
            data->three_tap_candidate = false;
        }
        if (data->three_tapdrag_second_touch && data->three_hold_candidate &&
            (elapsed > THREE_FINGER_TAP_MAX_MS ||
             iqs9151_abs32(data->three_dx) > THREE_FINGER_TAP_MOVE ||
             iqs9151_abs32(data->three_dy) > THREE_FINGER_TAP_MOVE)) {
            data->three_hold_candidate = false;
        }
        if (data->three_tapdrag_second_touch) {
            return true;
        }

        if (!data->three_swipe_sent && !data->three_hold_sent) {
            if (iqs9151_abs32(data->three_dx) >= CONFIG_INPUT_IQS9151_3F_SWIPE_THRESHOLD &&
                iqs9151_abs32(data->three_dx) >= iqs9151_abs32(data->three_dy)) {
                const uint16_t key = (data->three_dx < 0) ? INPUT_BTN_4 : INPUT_BTN_3;
                iqs9151_report_key_event(dev, key, true, true, K_FOREVER);
                iqs9151_report_key_event(dev, key, false, true, K_FOREVER);
                data->three_swipe_sent = true;
                return true;
            } else if (iqs9151_abs32(data->three_dy) >= CONFIG_INPUT_IQS9151_3F_SWIPE_THRESHOLD &&
                       iqs9151_abs32(data->three_dy) > iqs9151_abs32(data->three_dx)) {
                const uint16_t key = (data->three_dy < 0) ? INPUT_BTN_5 : INPUT_BTN_6;
                iqs9151_report_key_event(dev, key, true, true, K_FOREVER);
                iqs9151_report_key_event(dev, key, false, true, K_FOREVER);
                data->three_swipe_sent = true;
                return true;
            }
        }
        return true;
    }

    if (data->three_tapdrag_second_touch) {
        const int64_t elapsed = now_ms - data->three_down_ms;
        const bool second_tap_detected =
            (frame->finger_count == 0U) &&
            data->three_hold_candidate &&
            elapsed <= THREE_FINGER_TAP_MAX_MS &&
            iqs9151_abs32(data->three_dx) <= THREE_FINGER_TAP_MOVE &&
            iqs9151_abs32(data->three_dy) <= THREE_FINGER_TAP_MOVE;

        if (frame->finger_count > 0U) {
            data->three_hold_candidate = false;
            return true;
        }

        if (data->three_hold_sent) {
            iqs9151_release_hold(data, dev);
        }
        if (second_tap_detected &&
            IS_ENABLED(CONFIG_INPUT_IQS9151_3F_TAP_ENABLE)) {
            (void)iqs9151_emit_click(data, dev, INPUT_BTN_2);
        }

        iqs9151_three_finger_reset(data);
        return true;
    }

    if (data->three_release_pending) {
        const int64_t pending_ms = now_ms - data->three_release_pending_ms;

        if (frame->finger_count > 0U && frame->finger_count < 3U &&
            pending_ms <= THREE_FINGER_RELEASE_PENDING_MAX_MS) {
            return true;
        }

        if (frame->finger_count == 0U &&
            pending_ms <= THREE_FINGER_RELEASE_PENDING_MAX_MS &&
            !data->three_hold_sent && !data->three_swipe_sent &&
            data->three_tap_candidate) {
            const int64_t elapsed = now_ms - data->three_down_ms;
            if (elapsed <= THREE_FINGER_TAP_MAX_MS &&
                iqs9151_abs32(data->three_dx) <= THREE_FINGER_TAP_MOVE &&
                iqs9151_abs32(data->three_dy) <= THREE_FINGER_TAP_MOVE) {
                tap_detected = true;
            }
        }

        if (tap_detected) {
            if (IS_ENABLED(CONFIG_INPUT_IQS9151_3F_PRESSHOLD_ENABLE)) {
                tap_emitted = iqs9151_emit_hold_press(data, dev, INPUT_BTN_2);
            } else if (IS_ENABLED(CONFIG_INPUT_IQS9151_3F_TAP_ENABLE)) {
                tap_emitted = iqs9151_emit_click(data, dev, INPUT_BTN_2);
            } else {
                tap_emitted = true;
            }
        }
        if (tap_detected &&
            tap_emitted &&
            IS_ENABLED(CONFIG_INPUT_IQS9151_3F_PRESSHOLD_ENABLE)) {
            data->three_finger_click_pending = true;
            data->three_finger_click_pending_ms = now_ms;
            k_work_reschedule(&data->three_finger_click_work,
                              K_MSEC(THREE_FINGER_CLICK_HOLD_MAX_MS));
        }

        iqs9151_three_finger_reset(data);
        return true;
    }

    if (IS_ENABLED(CONFIG_INPUT_IQS9151_3F_TAP_ENABLE) &&
        !data->three_hold_sent && !data->three_swipe_sent &&
        data->three_tap_candidate) {
        const int64_t elapsed = now_ms - data->three_down_ms;

        if (frame->finger_count > 0U && frame->finger_count < 3U &&
            elapsed <= THREE_FINGER_TAP_MAX_MS &&
            iqs9151_abs32(data->three_dx) <= THREE_FINGER_TAP_MOVE &&
            iqs9151_abs32(data->three_dy) <= THREE_FINGER_TAP_MOVE) {
            data->three_release_pending = true;
            data->three_release_pending_ms = now_ms;
            return true;
        }

        if (frame->finger_count == 0U &&
            elapsed <= THREE_FINGER_TAP_MAX_MS &&
            iqs9151_abs32(data->three_dx) <= THREE_FINGER_TAP_MOVE &&
            iqs9151_abs32(data->three_dy) <= THREE_FINGER_TAP_MOVE) {
            tap_detected = true;
        }
    }

    if (tap_detected) {
        if (IS_ENABLED(CONFIG_INPUT_IQS9151_3F_PRESSHOLD_ENABLE)) {
            tap_emitted = iqs9151_emit_hold_press(data, dev, INPUT_BTN_2);
        } else if (IS_ENABLED(CONFIG_INPUT_IQS9151_3F_TAP_ENABLE)) {
            tap_emitted = iqs9151_emit_click(data, dev, INPUT_BTN_2);
        } else {
            tap_emitted = true;
        }
    }
    if (tap_detected &&
        tap_emitted &&
        IS_ENABLED(CONFIG_INPUT_IQS9151_3F_PRESSHOLD_ENABLE)) {
        data->three_finger_click_pending = true;
        data->three_finger_click_pending_ms = now_ms;
        k_work_reschedule(&data->three_finger_click_work,
                          K_MSEC(THREE_FINGER_CLICK_HOLD_MAX_MS));
    }

    iqs9151_three_finger_reset(data);
    return true;
}

static void iqs9151_reset_gesture_states(struct iqs9151_data *data,
                                         const struct device *dev,
                                         bool release_hold) {
    if (data->two_finger.active && data->two_finger.mode == IQS9151_2F_MODE_PINCH) {
        iqs9151_report_key_event(dev, data->pinch_key, false, true, K_FOREVER);
    }
    if (release_hold) {
        iqs9151_release_hold(data, dev);
    }

    iqs9151_one_finger_reset(&data->one_finger);
    iqs9151_two_finger_reset(&data->two_finger);
    iqs9151_clear_one_finger_click_pending(data);
    iqs9151_clear_two_finger_click_pending(data);
    iqs9151_clear_three_finger_click_pending(data);
    (void)k_work_cancel_delayable(&data->one_finger_click_work);
    (void)k_work_cancel_delayable(&data->two_finger_click_work);
    (void)k_work_cancel_delayable(&data->three_finger_click_work);
    data->two_finger_one_lead_valid = false;
    data->two_finger_tail_suppresses_cursor = false;
    data->three_finger_one_lead_valid = false;
    data->three_finger_two_lead_valid = false;
    iqs9151_three_finger_reset(data);
    iqs9151_reset_finger_history(data);
#ifdef CONFIG_INPUT_IQS9151_EDGE_GESTURES
    iqs9151_edge_end(data);
#endif
}

static void iqs9151_inertia_start(struct iqs9151_inertia_state *state,
                                  struct k_work_delayable *work,
                                  const struct iqs9151_inertia_params *params,
                                  int32_t ema_vx_fp, int32_t ema_vy_fp) {
    if (iqs9151_inertia_begin(state, params, ema_vx_fp, ema_vy_fp, k_uptime_get())) {
        k_work_schedule(work, K_MSEC(params->interval_ms));
    }
}

static bool iqs9151_inertia_step(struct iqs9151_inertia_state *state,
                                 const struct iqs9151_inertia_params *params,
                                 int32_t *out_x, int32_t *out_y) {
    return iqs9151_inertia_advance(state, params, k_uptime_get(), out_x, out_y);
}

static void iqs9151_inertia_scroll_work_cb(struct k_work *work) {
    struct k_work_delayable *dwork = k_work_delayable_from_work(work);
    struct iqs9151_data *data =
        CONTAINER_OF(dwork, struct iqs9151_data, inertia_scroll_work);
    const struct device *dev = data->dev;
    int32_t out_x;
    int32_t out_y;
    const struct iqs9151_inertia_params scroll_params =
        iqs9151_with_decay(&iqs9151_scroll_params, data->gesture.scroll_inertia_decay);

    const bool active =
        iqs9151_inertia_step(&data->inertia_scroll, &scroll_params, &out_x, &out_y);

    if (out_x > INT16_MAX) {
        out_x = INT16_MAX;
    } else if (out_x < INT16_MIN) {
        out_x = INT16_MIN;
    }
    if (out_y > INT16_MAX) {
        out_y = INT16_MAX;
    } else if (out_y < INT16_MIN) {
        out_y = INT16_MIN;
    }

    const bool have_x = out_x != 0;
    const bool have_y = out_y != 0;
    if (have_x) {
        iqs9151_report_rel_event(dev, INPUT_REL_HWHEEL, (int16_t)(-out_x), !have_y, K_NO_WAIT);
    }
    if (have_y) {
        iqs9151_report_rel_event(dev, INPUT_REL_WHEEL, (int16_t)out_y, true, K_NO_WAIT);
    }

    if (active) {
        k_work_schedule(&data->inertia_scroll_work,
                        K_MSEC(iqs9151_scroll_params.interval_ms));
    }
}

static bool iqs9151_should_suppress_cursor_for_two_finger_tail(
    struct iqs9151_data *data,
    const struct iqs9151_frame *frame,
    const struct iqs9151_frame *prev_frame,
    const struct iqs9151_two_finger_result *two_result) {
    bool suppress = data->two_finger_tail_suppresses_cursor;

    if (prev_frame->finger_count == 2U && frame->finger_count == 1U &&
        (two_result->scroll_ended || two_result->pinch_ended)) {
        suppress = true;
        data->two_finger_tail_suppresses_cursor = true;
    }

    if (frame->finger_count == 0U || frame->finger_count >= 2U) {
        data->two_finger_tail_suppresses_cursor = false;
    }

    return suppress;
}

/* Applies the narrow-side cursor speed, carrying the fraction to the next call. */
static int32_t iqs9151_scale_narrow(const struct iqs9151_data *data, int32_t *remainder,
                                    int32_t value) {
    const int32_t scaled = value * data->gesture.cursor_narrow_percent + *remainder;
    const int32_t out = scaled / 100;

    *remainder = scaled - out * 100;
    return out;
}

static void iqs9151_inertia_cursor_work_cb(struct k_work *work) {
    struct k_work_delayable *dwork = k_work_delayable_from_work(work);
    struct iqs9151_data *data =
        CONTAINER_OF(dwork, struct iqs9151_data, inertia_cursor_work);
    const struct device *dev = data->dev;
    int32_t out_x;
    int32_t out_y;
    const struct iqs9151_inertia_params cursor_params =
        iqs9151_with_decay(&iqs9151_cursor_params, data->gesture.cursor_inertia_decay);

    const bool active =
        iqs9151_inertia_step(&data->inertia_cursor, &cursor_params, &out_x, &out_y);
    int32_t *narrow = data->narrow_is_y ? &out_y : &out_x;
    *narrow = iqs9151_scale_narrow(data, &data->inertia_narrow_remainder, *narrow);

    if (out_x > INT16_MAX) {
        out_x = INT16_MAX;
    } else if (out_x < INT16_MIN) {
        out_x = INT16_MIN;
    }
    if (out_y > INT16_MAX) {
        out_y = INT16_MAX;
    } else if (out_y < INT16_MIN) {
        out_y = INT16_MIN;
    }

    const bool have_x = out_x != 0;
    const bool have_y = out_y != 0;
    if (have_x) {
        iqs9151_report_rel_event(dev, INPUT_REL_X, (int16_t)out_x, !have_y, K_NO_WAIT);
    }
    if (have_y) {
        iqs9151_report_rel_event(dev, INPUT_REL_Y, (int16_t)out_y, true, K_NO_WAIT);
    }

    if (active) {
        k_work_schedule(&data->inertia_cursor_work,
                        K_MSEC(iqs9151_cursor_params.interval_ms));
    }
}

static void iqs9151_one_finger_click_work_cb(struct k_work *work) {
    struct k_work_delayable *dwork = k_work_delayable_from_work(work);
    struct iqs9151_data *data =
        CONTAINER_OF(dwork, struct iqs9151_data, one_finger_click_work);

    if (!data->one_finger_click_pending) {
        return;
    }

    iqs9151_clear_one_finger_click_pending(data);
    if (data->hold_button == INPUT_BTN_0) {
        iqs9151_release_hold(data, data->dev);
    }
}

static void iqs9151_two_finger_click_work_cb(struct k_work *work) {
    struct k_work_delayable *dwork = k_work_delayable_from_work(work);
    struct iqs9151_data *data =
        CONTAINER_OF(dwork, struct iqs9151_data, two_finger_click_work);

    if (!data->two_finger_click_pending) {
        return;
    }

    iqs9151_clear_two_finger_click_pending(data);
    if (data->hold_button == INPUT_BTN_1) {
        iqs9151_release_hold(data, data->dev);
    }
}

static void iqs9151_three_finger_click_work_cb(struct k_work *work) {
    struct k_work_delayable *dwork = k_work_delayable_from_work(work);
    struct iqs9151_data *data =
        CONTAINER_OF(dwork, struct iqs9151_data, three_finger_click_work);

    if (!data->three_finger_click_pending) {
        return;
    }

    iqs9151_clear_three_finger_click_pending(data);
    if (data->hold_button == INPUT_BTN_2) {
        iqs9151_release_hold(data, data->dev);
    }
}

static int iqs9151_read_frame(const struct iqs9151_config *cfg,
                              struct iqs9151_frame *frame) {
    uint8_t raw_frame[IQS9151_FRAME_READ_SIZE];
    int ret;

    /* Read RelativeX(0x1014) .. Finger2Y(0x102E) in one transaction. */
    ret = iqs9151_i2c_read(cfg, IQS9151_ADDR_RELATIVE_X, raw_frame, sizeof(raw_frame));
    if (ret != 0) {
        return ret;
    }

    iqs9151_parse_frame(raw_frame, frame);
    return 0;
}

static bool iqs9151_handle_show_reset(struct iqs9151_data *data,
                                      const struct iqs9151_frame *frame) {
    const struct device *dev = data->dev;

    if ((frame->info_flags & IQS9151_INFO_SHOW_RESET) == 0U) {
        return false;
    }

    LOG_WRN("SHOW_RESET detected: info=0x%04x", frame->info_flags);
    iqs9151_reset_gesture_states(data, dev, true);
    iqs9151_inertia_cancel(&data->inertia_scroll, &data->inertia_scroll_work);
    iqs9151_inertia_cancel(&data->inertia_cursor, &data->inertia_cursor_work);
    iqs9151_ema_reset(&data->scroll_ema_x_fp, &data->scroll_ema_y_fp);
    iqs9151_ema_reset(&data->cursor_ema_x_fp, &data->cursor_ema_y_fp);
    iqs9151_motion_history_reset(&data->scroll_motion_history);
    iqs9151_motion_history_reset(&data->cursor_motion_history);
#ifdef CONFIG_INPUT_IQS9151_EDGE_DIAGNOSTICS
    data->edge_candidate = IQS9151_EDGE_NONE;
    data->edge_recognized = false;
#endif
    memset(&data->prev_frame, 0, sizeof(data->prev_frame));
    return true;
}

#ifdef CONFIG_INPUT_IQS9151_EDGE_DIAGNOSTICS
static void iqs9151_log_edge_diagnostic(struct iqs9151_data *data,
                                        const struct iqs9151_frame *frame,
                                        const struct iqs9151_frame *prev_frame,
                                        int64_t now_ms) {
    uint16_t x;
    uint16_t y;

    if (frame->finger_count != 1U) {
        if (prev_frame->finger_count == 1U) {
            LOG_INF("touch end: fingers=%u", (unsigned int)frame->finger_count);
        }
        if (data->edge_candidate != IQS9151_EDGE_NONE) {
            LOG_INF("edge end: side=%s recognized=%u",
                    iqs9151_edge_name(data->edge_candidate),
                    (unsigned int)data->edge_recognized);
        }
        data->edge_candidate = IQS9151_EDGE_NONE;
        data->edge_recognized = false;
        return;
    }

    if (!iqs9151_get_finger1_xy(frame, prev_frame, &x, &y)) {
        return;
    }

    if (prev_frame->finger_count == 0U) {
        data->edge_start_x = x;
        data->edge_start_y = y;
        data->edge_candidate =
            iqs9151_edge_at(x, y, &data->edge_bounds,
                            CONFIG_INPUT_IQS9151_EDGE_ZONE_PERCENT_SIDES,
                            CONFIG_INPUT_IQS9151_EDGE_ZONE_PERCENT_ENDS);
        data->edge_recognized = false;
        data->edge_last_sample_log_ms = now_ms;
        LOG_INF("touch down: x=%u y=%u edge=%s", x, y,
                iqs9151_edge_name(data->edge_candidate));
        return;
    }

    if (now_ms - data->edge_last_sample_log_ms >=
        CONFIG_INPUT_IQS9151_EDGE_DIAGNOSTICS_SAMPLE_MS) {
        LOG_INF("edge sample: x=%u y=%u", x, y);
        data->edge_last_sample_log_ms = now_ms;
    }

    if (data->edge_candidate == IQS9151_EDGE_NONE || data->edge_recognized) {
        return;
    }

    const int32_t dx = (int32_t)x - (int32_t)data->edge_start_x;
    const int32_t dy = (int32_t)y - (int32_t)data->edge_start_y;
    const bool vertical = data->edge_candidate == IQS9151_EDGE_LEFT ||
                          data->edge_candidate == IQS9151_EDGE_RIGHT;
    const int32_t along = vertical ? dy : dx;

    if (iqs9151_edge_movement_matches(data->edge_candidate, dx, dy,
                                      vertical ? CONFIG_INPUT_IQS9151_EDGE_START_MOVE_SIDES
                                               : CONFIG_INPUT_IQS9151_EDGE_START_MOVE_ENDS)) {
        data->edge_recognized = true;
        LOG_INF("edge recognized: side=%s direction=%s start=(%u,%u) now=(%u,%u) along=%d",
                iqs9151_edge_name(data->edge_candidate),
                along > 0 ? "positive" : "negative",
                data->edge_start_x, data->edge_start_y, x, y, along);
    }
}
#endif

static bool iqs9151_update_gesture_sessions(struct iqs9151_data *data,
                                            const struct iqs9151_frame *frame,
                                            const struct iqs9151_frame *prev_frame,
                                            struct iqs9151_two_finger_result *two_result) {
    const struct device *dev = data->dev;
    bool released_from_hold = false;

    if (frame->finger_count > 1U && data->one_finger_click_pending) {
        if (data->hold_button == INPUT_BTN_0) {
            iqs9151_release_hold(data, dev);
            released_from_hold = true;
        }
        iqs9151_clear_one_finger_click_pending(data);
        (void)k_work_cancel_delayable(&data->one_finger_click_work);
    }
    if (frame->finger_count > 2U && data->two_finger_click_pending) {
        if (data->hold_button == INPUT_BTN_1) {
            iqs9151_release_hold(data, dev);
            released_from_hold = true;
        }
        iqs9151_clear_two_finger_click_pending(data);
        (void)k_work_cancel_delayable(&data->two_finger_click_work);
    }
    if (frame->finger_count != 0U &&
        frame->finger_count != 3U &&
        data->three_finger_click_pending) {
        const int64_t armed_elapsed_ms =
            k_uptime_get() - data->three_finger_click_pending_ms;

        if (armed_elapsed_ms > THREE_FINGER_CLICK_HOLD_MAX_MS) {
            if (data->hold_button == INPUT_BTN_2) {
                iqs9151_release_hold(data, dev);
                released_from_hold = true;
            }
            iqs9151_clear_three_finger_click_pending(data);
            (void)k_work_cancel_delayable(&data->three_finger_click_work);
        } else {
            /* Keep 3F deferred-click armed during staged 0->1->2->3 re-entry. */
            return released_from_hold;
        }
    }
    if (frame->finger_count == 3U && data->one_finger.active) {
        const int64_t elapsed_ms = k_uptime_get() - data->one_finger.down_ms;

        data->three_finger_one_lead_valid =
            !data->one_finger.hold_sent &&
            data->one_finger.tap_candidate &&
            elapsed_ms <= THREE_FINGER_ONE_LEAD_MAX_MS &&
            iqs9151_abs32(data->one_finger.dx) <= data->gesture.one_finger_tap_move &&
            iqs9151_abs32(data->one_finger.dy) <= data->gesture.one_finger_tap_move;
        if (data->one_finger.hold_sent) {
            iqs9151_release_hold(data, dev);
            released_from_hold = true;
        }
        iqs9151_one_finger_reset(&data->one_finger);
    } else {
        data->three_finger_one_lead_valid = false;
    }

    if (frame->finger_count == 3U && data->two_finger.active) {
        const int64_t elapsed_ms = k_uptime_get() - data->two_finger.down_ms;

        data->three_finger_two_lead_valid =
            !data->two_finger.hold_sent &&
            data->two_finger.mode == IQS9151_2F_MODE_NONE &&
            data->two_finger.tap_candidate &&
            elapsed_ms <= THREE_FINGER_TWO_LEAD_MAX_MS &&
            iqs9151_abs32(data->two_finger.centroid_dx) <= data->gesture.two_finger_tap_move &&
            iqs9151_abs32(data->two_finger.centroid_dy) <= data->gesture.two_finger_tap_move &&
            iqs9151_abs32(data->two_finger.distance_delta) <= data->gesture.two_finger_tap_move;

        if (data->two_finger.mode == IQS9151_2F_MODE_SCROLL) {
            two_result->scroll_ended = true;
        } else if (data->two_finger.mode == IQS9151_2F_MODE_PINCH) {
            two_result->pinch_ended = true;
        }
        if (data->two_finger.hold_sent) {
            iqs9151_release_hold(data, dev);
            released_from_hold = true;
        }

        iqs9151_two_finger_reset(&data->two_finger);
        data->two_finger_one_lead_valid = false;
    } else {
        data->three_finger_two_lead_valid = false;
    }

    if (frame->finger_count == 2U && data->one_finger.active) {
        const int64_t elapsed_ms = k_uptime_get() - data->one_finger.down_ms;

        data->two_finger_one_lead_valid =
            !data->one_finger.hold_sent &&
            data->one_finger.tap_candidate &&
            elapsed_ms <= TWO_FINGER_ONE_LEAD_MAX_MS &&
            iqs9151_abs32(data->one_finger.dx) <= data->gesture.one_finger_tap_move &&
            iqs9151_abs32(data->one_finger.dy) <= data->gesture.one_finger_tap_move;
        if (data->one_finger.hold_sent) {
            iqs9151_release_hold(data, dev);
            released_from_hold = true;
        }
        iqs9151_one_finger_reset(&data->one_finger);
    } else {
        data->two_finger_one_lead_valid = false;
    }

    if (frame->finger_count != 1U && data->one_finger.active) {
        released_from_hold = iqs9151_one_finger_update(data, frame, prev_frame, dev);
    }
    if (frame->finger_count != 2U && data->two_finger.active) {
        iqs9151_two_finger_update(data, frame, prev_frame, dev, two_result);
    }
    if (frame->finger_count != 3U && data->three_active) {
        (void)iqs9151_three_finger_update(data, frame, prev_frame, dev);
    }

    switch (frame->finger_count) {
    case 1U:
        if (!(data->two_finger.active && data->two_finger.release_pending)) {
            if (!(data->three_active && data->three_release_pending)) {
                released_from_hold = iqs9151_one_finger_update(data, frame, prev_frame, dev);
            }
        }
        break;
    case 2U:
        if (!(data->three_active && data->three_release_pending)) {
            iqs9151_two_finger_update(data, frame, prev_frame, dev, two_result);
        }
        break;
    case 3U:
        (void)iqs9151_three_finger_update(data, frame, prev_frame, dev);
        break;
    default:
        break;
    }

    return released_from_hold;
}

static void iqs9151_update_inertia_ema(struct iqs9151_data *data,
                                       const struct iqs9151_frame *frame,
                                       const struct iqs9151_frame *prev_frame,
                                       const struct iqs9151_two_finger_result *two_result,
                                       int64_t now_ms,
                                       bool released_from_hold,
                                       bool cursor_moving,
                                       bool suppress_cursor_tail) {
    const bool finger1_started =
        (prev_frame->finger_count == 0U) && (frame->finger_count == 1U);
    const bool cursor_released =
        (prev_frame->finger_count == 1U) && (frame->finger_count == 0U);
    int32_t seed_vx_fp;
    int32_t seed_vy_fp;

    /* Cancel Inertial */
    if (two_result->scroll_started || frame->finger_count == 2U || finger1_started) {
        iqs9151_ema_reset(&data->scroll_ema_x_fp, &data->scroll_ema_y_fp);
        iqs9151_inertia_cancel(&data->inertia_scroll, &data->inertia_scroll_work);
    }
    if (two_result->scroll_active) {
        iqs9151_ema_update(&data->scroll_ema_x_fp, &data->scroll_ema_y_fp,
                           two_result->scroll_x, two_result->scroll_y,
                           iqs9151_scroll_params.ema_alpha);
        iqs9151_motion_history_push(&data->scroll_motion_history, two_result->scroll_x,
                                    two_result->scroll_y, now_ms);
    }

    if (suppress_cursor_tail) {
        iqs9151_inertia_cancel(&data->inertia_cursor, &data->inertia_cursor_work);
        iqs9151_ema_reset(&data->cursor_ema_x_fp, &data->cursor_ema_y_fp);
        iqs9151_motion_history_reset(&data->cursor_motion_history);
    } else {
        if (finger1_started) {
            iqs9151_ema_reset(&data->cursor_ema_x_fp, &data->cursor_ema_y_fp);
            iqs9151_motion_history_reset(&data->cursor_motion_history);
        }
        if (frame->finger_count == 1U && cursor_moving) {
            iqs9151_inertia_cancel(&data->inertia_cursor, &data->inertia_cursor_work);
            iqs9151_ema_update(&data->cursor_ema_x_fp, &data->cursor_ema_y_fp,
                               frame->rel_x, frame->rel_y, iqs9151_cursor_params.ema_alpha);
            iqs9151_motion_history_push(&data->cursor_motion_history, frame->rel_x,
                                        frame->rel_y, now_ms);
        }
    }

    /* Inertial Cursolling */
    if (cursor_released && !released_from_hold && !suppress_cursor_tail) {
        const struct iqs9151_inertia_params cursor_params =
            iqs9151_with_decay(&iqs9151_cursor_params, data->gesture.cursor_inertia_decay);

        if (data->gesture.cursor_inertia_enable && data->gesture.pointer_enable &&
            iqs9151_inertia_seed_from_history(&data->cursor_motion_history, &cursor_params,
                                              &iqs9151_cursor_gate_params, now_ms,
                                              &seed_vx_fp, &seed_vy_fp)) {
            iqs9151_inertia_start(&data->inertia_cursor, &data->inertia_cursor_work,
                                  &cursor_params, seed_vx_fp, seed_vy_fp);
        }
        iqs9151_ema_reset(&data->cursor_ema_x_fp, &data->cursor_ema_y_fp);
        iqs9151_motion_history_reset(&data->cursor_motion_history);
    }

    /* Inertial Scrolling */
    if (two_result->scroll_ended) {
        const struct iqs9151_inertia_params scroll_params =
            iqs9151_with_decay(&iqs9151_scroll_params, data->gesture.scroll_inertia_decay);

        if (data->gesture.scroll_inertia_enable &&
            iqs9151_inertia_seed_from_history(&data->scroll_motion_history, &scroll_params,
                                              &iqs9151_scroll_gate_params, now_ms,
                                              &seed_vx_fp, &seed_vy_fp)) {
            iqs9151_inertia_start(&data->inertia_scroll, &data->inertia_scroll_work,
                                  &scroll_params, seed_vx_fp, seed_vy_fp);
        }
        iqs9151_ema_reset(&data->scroll_ema_x_fp, &data->scroll_ema_y_fp);
        iqs9151_motion_history_reset(&data->scroll_motion_history);
    }
    if (two_result->pinch_active) {
        iqs9151_inertia_cancel(&data->inertia_scroll, &data->inertia_scroll_work);
        iqs9151_ema_reset(&data->scroll_ema_x_fp, &data->scroll_ema_y_fp);
        iqs9151_motion_history_reset(&data->scroll_motion_history);
    }
}

static void iqs9151_report_frame_events(const struct device *dev, struct iqs9151_data *data,
                                        const struct iqs9151_frame *frame,
                                        const struct iqs9151_two_finger_result *two_result,
                                        bool cursor_moving,
                                        bool suppress_cursor_tail) {
    if (two_result->pinch_started) {
        data->pinch_key = data->gesture.pinch_mode == IQS9151_PINCH_MODE_ACTION
                              ? IQS9151_EDGE_KEY_PINCH
                              : INPUT_BTN_7;
        iqs9151_report_key_event(dev, data->pinch_key, true, true, K_FOREVER);
    }
    if (two_result->pinch_ended) {
        iqs9151_report_key_event(dev, data->pinch_key, false, true, K_FOREVER);
    }
    const bool pinch_action = data->pinch_key == IQS9151_EDGE_KEY_PINCH;

    if (two_result->pinch_active) {
        if (pinch_action && two_result->pinch_step != 0) {
            /* Spreading is up for the edge processor. */
            iqs9151_report_rel_event(dev, INPUT_REL_Y, (int16_t)-two_result->pinch_step, true,
                                     K_NO_WAIT);
        } else if (!pinch_action && two_result->pinch_wheel != 0) {
            iqs9151_report_rel_event(dev, INPUT_REL_WHEEL, two_result->pinch_wheel, true, K_NO_WAIT);
        }
    } else if (two_result->scroll_active) {
        const bool have_x = two_result->scroll_x != 0;
        const bool have_y = two_result->scroll_y != 0;
        if (have_x) {
            iqs9151_report_rel_event(dev, INPUT_REL_HWHEEL, (int16_t)(-two_result->scroll_x),
                                     !have_y, K_NO_WAIT);
        }
        if (have_y) {
            iqs9151_report_rel_event(dev, INPUT_REL_WHEEL, two_result->scroll_y, true, K_NO_WAIT);
        }
    } else if (frame->finger_count == 1U && cursor_moving && !suppress_cursor_tail) {
        iqs9151_report_rel_event(dev, INPUT_REL_X, frame->rel_x, false, K_NO_WAIT);
        iqs9151_report_rel_event(dev, INPUT_REL_Y, frame->rel_y, true, K_NO_WAIT);
    }
}

static void iqs9151_edge_bounds_init(struct iqs9151_edge_bounds *bounds, uint16_t resolution_x) {
#if defined(CONFIG_INPUT_IQS9151_EDGE_DIAGNOSTICS) || defined(CONFIG_INPUT_IQS9151_EDGE_GESTURES)
    *bounds = (struct iqs9151_edge_bounds){
        .min_x = CONFIG_INPUT_IQS9151_EDGE_MIN_X,
        .max_x = CONFIG_INPUT_IQS9151_EDGE_MAX_X > 0 ? CONFIG_INPUT_IQS9151_EDGE_MAX_X : resolution_x,
        .min_y = CONFIG_INPUT_IQS9151_EDGE_MIN_Y,
        .max_y = CONFIG_INPUT_IQS9151_EDGE_MAX_Y > 0 ? CONFIG_INPUT_IQS9151_EDGE_MAX_Y
                                                     : CONFIG_INPUT_IQS9151_RESOLUTION_Y,
    };
#else
    ARG_UNUSED(bounds);
    ARG_UNUSED(resolution_x);
#endif
}

/* Delays this frame's one-finger movement; see struct iqs9151_lift_delay. */
static void iqs9151_lift_delay_filter(struct iqs9151_lift_delay *delay, uint16_t delay_ms,
                                      struct iqs9151_frame *frame, int64_t now_ms) {
    if (frame->finger_count != 1U) {
        /* Lifted (or more fingers): the movement still held back is dropped. */
        delay->count = 0U;
        return;
    }
    if (delay_ms == 0U) {
        delay->count = 0U;
        return;
    }

    /* A full queue sends its oldest movement early rather than losing it. */
    int32_t out_x = 0;
    int32_t out_y = 0;
    if (delay->count == LIFT_DELAY_SLOTS) {
        out_x += delay->xs[delay->head];
        out_y += delay->ys[delay->head];
        delay->head = (delay->head + 1U) % LIFT_DELAY_SLOTS;
        delay->count--;
    }
    const uint8_t tail = (delay->head + delay->count) % LIFT_DELAY_SLOTS;
    delay->times[tail] = now_ms;
    delay->xs[tail] = frame->rel_x;
    delay->ys[tail] = frame->rel_y;
    delay->count++;

    while (delay->count > 0U && now_ms - delay->times[delay->head] >= delay_ms) {
        out_x += delay->xs[delay->head];
        out_y += delay->ys[delay->head];
        delay->head = (delay->head + 1U) % LIFT_DELAY_SLOTS;
        delay->count--;
    }
    frame->rel_x = (int16_t)CLAMP(out_x, INT16_MIN, INT16_MAX);
    frame->rel_y = (int16_t)CLAMP(out_y, INT16_MIN, INT16_MAX);
}

static void iqs9151_process_frame(struct iqs9151_data *data,
                                  const struct iqs9151_frame *raw_frame,
                                  int64_t now_ms) {
    struct iqs9151_frame filtered = *raw_frame;

    iqs9151_lift_delay_filter(&data->lift_delay, data->gesture.lift_delay_ms, &filtered, now_ms);
    const struct iqs9151_frame *frame = &filtered;
    const struct device *dev = data->dev;
    const struct iqs9151_frame prev_frame = data->prev_frame;
    struct iqs9151_two_finger_result two_result;
    const bool cursor_moving =
        (frame->trackpad_flags & IQS9151_TP_MOVEMENT_DETECTED) != 0U;
    bool released_from_hold;
    bool suppress_cursor_tail;

    iqs9151_two_finger_result_reset(&two_result);

    if (iqs9151_handle_show_reset(data, frame)) {
        return;
    }

#ifdef CONFIG_INPUT_IQS9151_EDGE_DIAGNOSTICS
    iqs9151_log_edge_diagnostic(data, frame, &prev_frame, now_ms);
#endif

    released_from_hold =
        iqs9151_update_gesture_sessions(data, frame, &prev_frame, &two_result);
    suppress_cursor_tail =
        iqs9151_should_suppress_cursor_for_two_finger_tail(data, frame, &prev_frame,
                                                           &two_result);

    if (frame->finger_count == 3U || data->three_active) {
        iqs9151_inertia_cancel(&data->inertia_scroll, &data->inertia_scroll_work);
        iqs9151_inertia_cancel(&data->inertia_cursor, &data->inertia_cursor_work);
        iqs9151_ema_reset(&data->scroll_ema_x_fp, &data->scroll_ema_y_fp);
        iqs9151_ema_reset(&data->cursor_ema_x_fp, &data->cursor_ema_y_fp);
        iqs9151_motion_history_reset(&data->scroll_motion_history);
        iqs9151_motion_history_reset(&data->cursor_motion_history);
    }

    if (data->one_finger.active && data->one_finger.hold_sent) {
        iqs9151_inertia_cancel(&data->inertia_cursor, &data->inertia_cursor_work);
        iqs9151_motion_history_reset(&data->cursor_motion_history);
    }

    bool edge_holds_cursor = false;
#ifdef CONFIG_INPUT_IQS9151_EDGE_GESTURES
    edge_holds_cursor = iqs9151_edge_update(data, frame, &prev_frame, cursor_moving);
#endif
#ifdef CONFIG_INPUT_IQS9151_CIRCLE_SCROLL
    edge_holds_cursor = iqs9151_circle_frame(data, frame, &prev_frame) || edge_holds_cursor;
#endif

    /* With the pointer off, one finger only moves through a recognized edge. */
    bool pointer_off = !data->gesture.pointer_enable;
#ifdef CONFIG_INPUT_IQS9151_EDGE_GESTURES
    pointer_off = pointer_off && data->edge_gesture.state != IQS9151_EDGE_STATE_ACTIVE;
#endif

    /* The narrow-side cursor speed applies to the pointer only, not to edges. */
    struct iqs9151_frame cursor_frame = *frame;
    bool edge_active = false;
#ifdef CONFIG_INPUT_IQS9151_EDGE_GESTURES
    edge_active = data->edge_gesture.state == IQS9151_EDGE_STATE_ACTIVE;
#endif
    if (frame->finger_count == 1U && !edge_active) {
        int16_t *narrow = data->narrow_is_y ? &cursor_frame.rel_y : &cursor_frame.rel_x;
        *narrow = (int16_t)CLAMP(
            iqs9151_scale_narrow(data, &data->cursor_narrow_remainder, *narrow), INT16_MIN,
            INT16_MAX);
    } else {
        data->cursor_narrow_remainder = 0;
    }

    iqs9151_report_frame_events(dev, data, &cursor_frame, &two_result, cursor_moving,
                                suppress_cursor_tail || edge_holds_cursor || pointer_off);

    LOG_DBG("rel x=%d y=%d info=0x%04x tp=0x%04x finger=%d f1x=%u f1y=%u f2x=%u f2y=%u",
            frame->rel_x, frame->rel_y, frame->info_flags, frame->trackpad_flags,
            frame->finger_count, frame->finger1_x, frame->finger1_y,
            frame->finger2_x, frame->finger2_y);
    LOG_DBG("gesture_state: hold_button=0x%04x 2f_mode=%d",
            data->hold_button,
            data->two_finger.mode);

    iqs9151_update_inertia_ema(data, frame, &prev_frame, &two_result, now_ms,
                               released_from_hold, cursor_moving,
                               suppress_cursor_tail);
#ifdef CONFIG_INPUT_IQS9151_EDGE_GESTURES
    if (data->edge_gesture.cancel_inertia) {
        iqs9151_inertia_cancel(&data->inertia_cursor, &data->inertia_cursor_work);
        iqs9151_motion_history_reset(&data->cursor_motion_history);
        data->edge_gesture.cancel_inertia = false;
    }
#endif
#ifdef CONFIG_INPUT_IQS9151_CIRCLE_SCROLL
    if (data->circle_cancel_inertia) {
        iqs9151_inertia_cancel(&data->inertia_cursor, &data->inertia_cursor_work);
        iqs9151_motion_history_reset(&data->cursor_motion_history);
        data->circle_cancel_inertia = false;
    }
#endif
    iqs9151_update_prev_frame(data, frame, &prev_frame);
    iqs9151_push_finger_history(data, frame->finger_count, now_ms);
}

static struct k_spinlock iqs9151_touch_lock;

static uint16_t iqs9151_touch_channel_count(const struct iqs9151_config *cfg) {
    uint8_t rx_count;
    uint8_t tx_count;

    if (cfg->custom_electrodes) {
        rx_count = (uint8_t)cfg->electrodes.rx_count;
        tx_count = (uint8_t)cfg->electrodes.tx_count;
    } else {
        rx_count = iqs9151_main_config[0x11E3U - IQS9151_MAIN_CONFIG_START];
        tx_count = iqs9151_main_config[0x11E4U - IQS9151_MAIN_CONFIG_START];
    }
    return MIN((uint16_t)rx_count * tx_count, IQS9151_TOUCH_CHANNELS_MAX);
}

/* The largest rise of a count over its reference, in 1/1000 of the reference. */
static uint16_t iqs9151_touch_peak_permille(const uint8_t *counts, const uint8_t *references,
                                            uint16_t channels) {
    uint32_t peak = 0;

    for (uint16_t i = 0; i < channels; i++) {
        const uint32_t count = sys_get_le16(&counts[i * 2U]);
        const uint32_t reference = sys_get_le16(&references[i * 2U]);

        if (reference == 0U || count <= reference) {
            continue;
        }
        peak = MAX(peak, (count - reference) * 1000U / reference);
    }
    return (uint16_t)MIN(peak, UINT16_MAX);
}

static void iqs9151_touch_signal_store(struct iqs9151_data *data,
                                       const struct iqs9151_touch_signal *signal) {
    k_spinlock_key_t key = k_spin_lock(&iqs9151_touch_lock);
    uint16_t seq = data->touch_signal.seq + 1U;

    data->touch_signal = *signal;
    data->touch_signal.seq = seq == 0U ? 1U : seq;
    k_spin_unlock(&iqs9151_touch_lock, key);
}

/*
 * While monitoring is on, reads the channel counts and references every
 * IQS9151_TOUCH_SIGNAL_INTERVAL_MS during a touch. The frame read has closed
 * the RDY window, so these reads wait for the next one.
 */
static void iqs9151_touch_sample(struct iqs9151_data *data, const struct iqs9151_frame *frame,
                                 int64_t now_ms) {
    static uint8_t counts[IQS9151_TOUCH_CHANNELS_MAX * 2U];
    static uint8_t references[IQS9151_TOUCH_CHANNELS_MAX * 2U];
    const struct iqs9151_config *cfg = data->dev->config;
    struct iqs9151_touch_signal signal = {0};
    bool was_touching;

    k_spinlock_key_t key = k_spin_lock(&iqs9151_touch_lock);
    const bool monitoring = now_ms < data->touch_monitor_until_ms;
    was_touching = data->touch_signal.touching;
    k_spin_unlock(&iqs9151_touch_lock, key);

    if (!monitoring) {
        return;
    }

    if (frame->finger_count == 0U) {
        if (was_touching) {
            iqs9151_touch_signal_store(data, &signal);
        }
        return;
    }
    if ((now_ms - data->touch_signal_last_ms) < IQS9151_TOUCH_SIGNAL_INTERVAL_MS) {
        return;
    }
    data->touch_signal_last_ms = now_ms;

    const uint16_t channels = iqs9151_touch_channel_count(cfg);
    if (iqs9151_i2c_read(cfg, IQS9151_ADDR_TP_COUNTS, counts, channels * 2U) != 0 ||
        iqs9151_i2c_read(cfg, IQS9151_ADDR_TP_REFERENCES, references, channels * 2U) != 0) {
        return;
    }

    signal.touching = true;
    signal.peak_permille = iqs9151_touch_peak_permille(counts, references, channels);
    signal.x = frame->finger1_x;
    signal.y = frame->finger1_y;
    if (data->edge_bounds.max_x > data->edge_bounds.min_x &&
        data->edge_bounds.max_y > data->edge_bounds.min_y) {
        signal.min_x = data->edge_bounds.min_x;
        signal.max_x = data->edge_bounds.max_x;
        signal.min_y = data->edge_bounds.min_y;
        signal.max_y = data->edge_bounds.max_y;
    } else {
        signal.max_x = cfg->resolution_x;
        signal.max_y = CONFIG_INPUT_IQS9151_RESOLUTION_Y;
    }
    iqs9151_touch_signal_store(data, &signal);
}

static void iqs9151_work_cb(struct k_work *work) {
    struct iqs9151_data *data = CONTAINER_OF(work, struct iqs9151_data, work);
    const struct device *dev = data->dev;
    const struct iqs9151_config *cfg = dev->config;
    struct iqs9151_frame frame;
    int ret;
    const int64_t now_ms = k_uptime_get();

    ret = iqs9151_read_frame(cfg, &frame);
    if (ret != 0) {
        LOG_ERR("frame read failed (%d)", ret);
        return;
    }

    iqs9151_process_frame(data, &frame, now_ms);
    iqs9151_touch_sample(data, &frame, now_ms);
}

static void iqs9151_gpio_cb(const struct device *port, struct gpio_callback *cb, uint32_t pins) {
    struct iqs9151_data *data = CONTAINER_OF(cb, struct iqs9151_data, gpio_cb);
    k_work_submit(&data->work);
}

static int iqs9151_set_interrupt(const struct device *dev, const bool en) {
    const struct iqs9151_config *config = dev->config;
    int ret = gpio_pin_interrupt_configure_dt( &config->irq_gpio, en ? GPIO_INT_EDGE_TO_ACTIVE : GPIO_INT_DISABLE);
    if (ret < 0) {
        LOG_ERR("can't set interrupt");
    }
    return ret;
}

static int iqs9151_run_ati(const struct iqs9151_config *config) {
    uint8_t ctrl[2];
    /* System Control is little-endian; Re-ATI occupies bits 5 and 6. */
    uint16_t value = SYSTEM_CONTROL_0 | ((uint16_t)SYSTEM_CONTROL_1 << 8) |
                     IQS9151_SYS_CTRL_ALP_RE_ATI | IQS9151_SYS_CTRL_TP_RE_ATI;
    sys_put_le16(value, ctrl);
    return iqs9151_i2c_write(config, IQS9151_ADDR_SYSTEM_CONTROL, ctrl, sizeof(ctrl));
}

/*
 * The device only answers I2C while RDY is active, so polling outside that
 * window NACKs. Skip reads until RDY is active and retry failed reads until the
 * timeout. Only the trackpad ATI gates start-up: the ALP ATI can keep running
 * well after the trackpad is ready, and it only affects low-power wake.
 */
static int iqs9151_wait_for_ati(const struct device *dev, uint16_t timeout_ms) {
    const struct iqs9151_config *cfg = dev->config;
    int64_t start_ms = k_uptime_get();
    int last_ret = 0;

    while ((k_uptime_get() - start_ms) < timeout_ms) {
        uint8_t ctrl[2];
        uint16_t value;

        if (!gpio_pin_get_dt(&cfg->irq_gpio)) {
            k_sleep(K_MSEC(1));
            continue;
        }

        last_ret = iqs9151_i2c_read(cfg, IQS9151_ADDR_SYSTEM_CONTROL, ctrl, sizeof(ctrl));
        if (last_ret == 0) {
            value = sys_get_le16(ctrl);
            if ((value & IQS9151_SYS_CTRL_TP_RE_ATI) == 0U) {
                if ((value & IQS9151_SYS_CTRL_ALP_RE_ATI) != 0U) {
                    LOG_WRN("ALP ATI still running");
                }
                return 0;
            }
        }

        k_sleep(K_MSEC(IQS9151_ATI_POLL_INTERVAL_MS));
    }

    LOG_ERR("ATI timeout after %dms (last read %d)", timeout_ms, last_ret);
    return -EIO;
}

static int iqs9151_forced_write(const struct iqs9151_config *cfg, uint16_t reg,
                                const uint8_t *buf, size_t len) {
    int ret = -EIO;

    for (int attempt = 0; attempt < IQS9151_FORCED_RETRIES; attempt++) {
        ret = iqs9151_i2c_write(cfg, reg, buf, len);
        if (ret == 0) {
            return 0;
        }
        k_sleep(K_MSEC(IQS9151_FORCED_RETRY_MS));
    }
    return ret;
}

static int iqs9151_forced_read(const struct iqs9151_config *cfg, uint16_t reg, uint8_t *buf,
                               size_t len) {
    int ret = -EIO;

    for (int attempt = 0; attempt < IQS9151_FORCED_RETRIES; attempt++) {
        ret = iqs9151_i2c_read(cfg, reg, buf, len);
        if (ret == 0) {
            return 0;
        }
        k_sleep(K_MSEC(IQS9151_FORCED_RETRY_MS));
    }
    return ret;
}

/*
 * Runtime trackpad ATI. In event mode RDY stays inactive without touch, so
 * this polls System Control outside the window; the device does not answer
 * until the ATI is done. The ALP ATI is left alone: it only affects wake-up.
 */
static int iqs9151_runtime_ati(const struct iqs9151_config *cfg, uint16_t target,
                               uint8_t *ati_state, uint16_t *compensation_max) {
    static uint8_t compensation[IQS9151_TOUCH_CHANNELS_MAX * 2U];
    uint8_t buf[2];
    uint16_t value;
    int ret;

    *ati_state = IQS9151_TOUCH_ATI_FAILED;
    *compensation_max = 0;

    sys_put_le16(target, buf);
    ret = iqs9151_forced_write(cfg, IQS9151_ADDR_TRACKPAD_ATI_TARGET, buf, sizeof(buf));
    if (ret != 0) {
        return ret;
    }
    ret = iqs9151_forced_read(cfg, IQS9151_ADDR_SYSTEM_CONTROL, buf, sizeof(buf));
    if (ret != 0) {
        return ret;
    }
    value = sys_get_le16(buf) | IQS9151_SYS_CTRL_TP_RE_ATI;
    sys_put_le16(value, buf);
    ret = iqs9151_forced_write(cfg, IQS9151_ADDR_SYSTEM_CONTROL, buf, sizeof(buf));
    if (ret != 0) {
        return ret;
    }

    const int64_t start_ms = k_uptime_get();
    for (;;) {
        k_sleep(K_MSEC(IQS9151_ATI_POLL_INTERVAL_MS));
        if (iqs9151_i2c_read(cfg, IQS9151_ADDR_SYSTEM_CONTROL, buf, sizeof(buf)) == 0 &&
            (sys_get_le16(buf) & IQS9151_SYS_CTRL_TP_RE_ATI) == 0U) {
            break;
        }
        if ((k_uptime_get() - start_ms) >= IQS9151_RUNTIME_ATI_TIMEOUT_MS) {
            return -ETIMEDOUT;
        }
    }

    ret = iqs9151_forced_read(cfg, IQS9151_ADDR_INFO_FLAGS, buf, sizeof(buf));
    if (ret != 0) {
        return ret;
    }
    const bool ati_error = (sys_get_le16(buf) & IQS9151_INFO_TP_ATI_ERROR) != 0U;

    const uint16_t channels = iqs9151_touch_channel_count(cfg);
    if (iqs9151_forced_read(cfg, IQS9151_ADDR_TP_ATI_COMPENSATION, compensation,
                            channels * 2U) == 0) {
        for (uint16_t i = 0; i < channels; i++) {
            *compensation_max = MAX(*compensation_max, sys_get_le16(&compensation[i * 2U]) &
                                                           IQS9151_TP_ATI_COMPENSATION_MASK);
        }
    }

    *ati_state = ati_error ? IQS9151_TOUCH_ATI_ERROR : IQS9151_TOUCH_ATI_OK;
    return 0;
}

static void iqs9151_touch_work_cb(struct k_work *work) {
    struct iqs9151_data *data = CONTAINER_OF(work, struct iqs9151_data, touch_work);
    const struct iqs9151_config *cfg = data->dev->config;
    struct iqs9151_touch_config requested;
    struct iqs9151_touch_config applied;
    bool ran_ati = false;
    uint8_t ati_state = IQS9151_TOUCH_ATI_NONE;
    uint16_t compensation_max = 0;

    k_spinlock_key_t key = k_spin_lock(&iqs9151_touch_lock);
    requested = data->touch_requested;
    applied = data->touch_status.applied;
    k_spin_unlock(&iqs9151_touch_lock, key);

    if (requested.touch_set != applied.touch_set || requested.touch_clear != applied.touch_clear) {
        const uint8_t thresholds[2] = {requested.touch_set, requested.touch_clear};
        int ret = iqs9151_forced_write(cfg, IQS9151_ADDR_TRACKPAD_TOUCH_THRESHOLDS, thresholds,
                                       sizeof(thresholds));

        if (ret == 0) {
            applied.touch_set = requested.touch_set;
            applied.touch_clear = requested.touch_clear;
        } else {
            LOG_WRN("Touch thresholds not written (%d)", ret);
        }
    }

    if (requested.ati_target != applied.ati_target) {
        int ret = iqs9151_runtime_ati(cfg, requested.ati_target, &ati_state, &compensation_max);

        ran_ati = true;
        if (ret == 0) {
            applied.ati_target = requested.ati_target;
        } else {
            LOG_WRN("Runtime ATI for target %u failed (%d)", requested.ati_target, ret);
        }
        LOG_INF("ATI target %u: state %u, compensation max %u", requested.ati_target, ati_state,
                compensation_max);
    }

    key = k_spin_lock(&iqs9151_touch_lock);
    data->touch_status.applied = applied;
    if (ran_ati) {
        data->touch_status.ati_state = ati_state;
        data->touch_status.compensation_max = compensation_max;
    }
    data->touch_status.seq++;
    const bool again = memcmp(&data->touch_requested, &requested, sizeof(requested)) != 0;
    k_spin_unlock(&iqs9151_touch_lock, key);

    if (again) {
        k_work_submit(&data->touch_work);
    }
}

void iqs9151_touch_config_default(struct iqs9151_touch_config *config) {
    *config = (struct iqs9151_touch_config){
        .touch_set = CONFIG_INPUT_IQS9151_TOUCH_SET_THRESHOLD,
        .touch_clear = CONFIG_INPUT_IQS9151_TOUCH_CLEAR_THRESHOLD,
        .ati_target = CONFIG_INPUT_IQS9151_ATI_TARGETCOUNT,
    };
}

int iqs9151_touch_config_get(const struct device *dev, struct iqs9151_touch_config *config) {
    if (dev == NULL || config == NULL) {
        return -EINVAL;
    }

    const struct iqs9151_data *data = dev->data;
    k_spinlock_key_t key = k_spin_lock(&iqs9151_touch_lock);
    *config = data->touch_requested;
    k_spin_unlock(&iqs9151_touch_lock, key);
    return 0;
}

int iqs9151_touch_config_set(const struct device *dev, const struct iqs9151_touch_config *config) {
    if (dev == NULL || config == NULL || config->touch_set < IQS9151_TOUCH_THRESHOLD_MIN ||
        config->touch_clear < IQS9151_TOUCH_THRESHOLD_MIN ||
        config->touch_clear > config->touch_set ||
        config->ati_target < IQS9151_TOUCH_ATI_TARGET_MIN ||
        config->ati_target > IQS9151_TOUCH_ATI_TARGET_MAX) {
        return -EINVAL;
    }

    struct iqs9151_data *data = dev->data;
    k_spinlock_key_t key = k_spin_lock(&iqs9151_touch_lock);
    const bool changed = memcmp(&data->touch_requested, config, sizeof(*config)) != 0;
    data->touch_requested = *config;
    if (changed && config->ati_target != data->touch_status.applied.ati_target) {
        data->touch_status.ati_state = IQS9151_TOUCH_ATI_RUNNING;
    }
    k_spin_unlock(&iqs9151_touch_lock, key);

    if (changed) {
        k_work_submit(&data->touch_work);
    }
    return 0;
}

int iqs9151_touch_status_get(const struct device *dev, struct iqs9151_touch_status *status) {
    if (dev == NULL || status == NULL) {
        return -EINVAL;
    }

    const struct iqs9151_data *data = dev->data;
    k_spinlock_key_t key = k_spin_lock(&iqs9151_touch_lock);
    *status = data->touch_status;
    k_spin_unlock(&iqs9151_touch_lock, key);
    return 0;
}

int iqs9151_touch_signal_monitor(const struct device *dev, uint16_t duration_ms) {
    if (dev == NULL) {
        return -EINVAL;
    }

    struct iqs9151_data *data = dev->data;
    k_spinlock_key_t key = k_spin_lock(&iqs9151_touch_lock);
    data->touch_monitor_until_ms = k_uptime_get() + duration_ms;
    k_spin_unlock(&iqs9151_touch_lock, key);
    return 0;
}

int iqs9151_touch_signal_get(const struct device *dev, struct iqs9151_touch_signal *signal) {
    if (dev == NULL || signal == NULL) {
        return -EINVAL;
    }

    const struct iqs9151_data *data = dev->data;
    k_spinlock_key_t key = k_spin_lock(&iqs9151_touch_lock);
    *signal = data->touch_signal;
    k_spin_unlock(&iqs9151_touch_lock, key);
    return 0;
}

static int iqs9151_ack_reset(const struct device *dev) {
    const struct iqs9151_config *cfg = dev->config;
    uint8_t ctrl[2];
    int ret;

    ret = iqs9151_i2c_read(cfg, IQS9151_ADDR_SYSTEM_CONTROL, ctrl, sizeof(ctrl));
    if (ret != 0) {
        LOG_ERR("Read SYSTEM CONTROL(ACK_RESET) failed (%d)", ret);
        return ret;
    }

    uint16_t config = sys_get_le16(ctrl);
    config |= IQS9151_SYS_CTRL_ACK_RESET;
    sys_put_le16(config, ctrl);

    iqs9151_wait_for_ready(dev, 500);

    ret = iqs9151_i2c_write(cfg, IQS9151_ADDR_SYSTEM_CONTROL, ctrl, sizeof(ctrl));
    if (ret != 0) {
        LOG_ERR("Wrte SYSTEM CONTROL(ACK_RESET) failed (%d)", ret);
        return ret;
    }

    k_msleep(IQS9151_RSTD_DELAY_MS);
    return ret;
}

static int iqs9151_wait_for_show_reset(const struct device *dev, uint16_t timeout_ms) {
    const struct iqs9151_config *cfg = dev->config;
    int64_t start_ms = k_uptime_get();

    while ((k_uptime_get() - start_ms) < timeout_ms) {
        uint8_t info[2];
        int ret;

        iqs9151_wait_for_ready(dev, 100);
        ret = iqs9151_i2c_read(cfg, IQS9151_ADDR_INFO_FLAGS, info, sizeof(info));
        if (ret != 0) {
            return ret;
        }

        if ((sys_get_le16(info) & IQS9151_INFO_SHOW_RESET) != 0U) {
            return 0;
        }

        k_sleep(K_MSEC(IQS9151_ATI_POLL_INTERVAL_MS));
    }

    LOG_ERR("Show Reset timeout after %dms", timeout_ms);
    return -EIO;
}

static int iqs9151_sw_reset(const struct device *dev) {
    const struct iqs9151_config *cfg = dev->config;
    uint8_t ctrl[2];
    int ret;

    ret = iqs9151_i2c_read(cfg, IQS9151_ADDR_SYSTEM_CONTROL, ctrl, sizeof(ctrl));
    if (ret != 0) {
        LOG_ERR("Read SYSTEM CONTROL(SW_RESET) failed (%d)", ret);
        return ret;
    }

    uint16_t config = sys_get_le16(ctrl);
    config |= IQS9151_SYS_CTRL_SW_RESET;
    sys_put_le16(config, ctrl);

    iqs9151_wait_for_ready(dev, 500);

    ret = iqs9151_i2c_write(cfg, IQS9151_ADDR_SYSTEM_CONTROL, ctrl, sizeof(ctrl));
    if (ret != 0) {
        LOG_ERR("Wrte SYSTEM CONTROL(SW_RESET) failed (%d)", ret);
        return ret;
    }

    ret = iqs9151_wait_for_show_reset(dev, 3000);
    if (ret != 0) {
        return ret;
    }

    return ret;
}

static int iqs9151_set_event_mode(const struct device *dev) {
    const struct iqs9151_config *cfg = dev->config;
    uint8_t config_settings[2];

    int ret = iqs9151_i2c_read(cfg, IQS9151_ADDR_CONFIG_SETTINGS, config_settings, sizeof(config_settings));
    if (ret != 0) {
        return ret;
    }

    uint16_t settings = sys_get_le16(config_settings);
    settings |= IQS9151_CFG_EVENT_MODE;
    sys_put_le16(settings, config_settings);

    iqs9151_wait_for_ready(dev, 500);

    return iqs9151_i2c_write(cfg, IQS9151_ADDR_CONFIG_SETTINGS, config_settings, sizeof(config_settings));
}

static int iqs9151_configure(const struct device *dev) {
    const struct iqs9151_config *cfg = dev->config;
    struct iqs9151_electrode_registers electrodes;
    uint8_t main_config[sizeof(iqs9151_main_config)];
    const uint8_t *config_data = iqs9151_main_config;
    const uint8_t *map_data = iqs9151_rxtx_map;
    const uint8_t *disable_data = iqs9151_channel_disable;
    int ret;

    if (cfg->custom_electrodes) {
        ret = iqs9151_build_electrodes(&cfg->electrodes, &electrodes);
        if (ret) {
            LOG_ERR("Invalid Rx/Tx electrode configuration");
            return ret;
        }
        memcpy(main_config, iqs9151_main_config, sizeof(main_config));
        iqs9151_patch_main_config(main_config, &cfg->electrodes, &electrodes);
        config_data = main_config;
        map_data = electrodes.map;
        disable_data = electrodes.channel_disable;
    }

    iqs9151_wait_for_ready(dev, 500);

    if (!cfg->custom_electrodes) {
        /* These ATI compensation values were measured on the original PCB. */
        ret = iqs9151_write_chunks(dev, cfg, IQS9151_ADDR_ALP_COMPENSATION,
                                   iqs9151_alp_compensation,
                                   ARRAY_SIZE(iqs9151_alp_compensation));
        if (ret) {
            return ret;
        }
    }
    ret = iqs9151_write_chunks(dev, cfg, IQS9151_ADDR_SETTINGS_MINOR,
                                    config_data,
                                    ARRAY_SIZE(iqs9151_main_config));
    if (ret) {
        return ret;
    }
    ret = iqs9151_write_chunks(dev, cfg, IQS9151_ADDR_RX_TX_MAPPING,
                                    map_data,
                                    ARRAY_SIZE(iqs9151_rxtx_map));
    if (ret) {
        return ret;
    }
    ret = iqs9151_write_chunks(dev, cfg, IQS9151_ADDR_CHANNEL_DISABLE,
                                    disable_data,
                                    ARRAY_SIZE(iqs9151_channel_disable));
    if (ret) {
        return ret;
    }
    ret = iqs9151_write_chunks(dev, cfg, IQS9151_ADDR_SNAP_ENABLE,
                                    iqs9151_snap_enable,
                                    ARRAY_SIZE(iqs9151_snap_enable));
    if (ret) {
        return ret;
    }
    return ret;
}

static int iqs9151_apply_kconfig_overrides(const struct device *dev) {
    const struct iqs9151_config *cfg = dev->config;
    uint16_t rotate_bits = 0U;
    int ret;

    /* 90/270 are counterclockwise. */
    if (IS_ENABLED(CONFIG_INPUT_IQS9151_ROTATE_90)) {
        rotate_bits = IQS9151_TRACKPAD_SETTING_SWITCH_XY |
                      IQS9151_TRACKPAD_SETTING_FLIP_Y;
    } else if (IS_ENABLED(CONFIG_INPUT_IQS9151_ROTATE_180)) {
        rotate_bits = IQS9151_TRACKPAD_SETTING_FLIP_X |
                      IQS9151_TRACKPAD_SETTING_FLIP_Y;
    } else if (IS_ENABLED(CONFIG_INPUT_IQS9151_ROTATE_270)) {
        rotate_bits = IQS9151_TRACKPAD_SETTING_SWITCH_XY |
                      IQS9151_TRACKPAD_SETTING_FLIP_X;
    }

    ret = iqs9151_update_bits_u16(cfg, IQS9151_ADDR_TRACKPAD_SETTINGS,
                                  IQS9151_TRACKPAD_SETTING_FLIP_X |
                                      IQS9151_TRACKPAD_SETTING_FLIP_Y |
                                      IQS9151_TRACKPAD_SETTING_SWITCH_XY,
                                  rotate_bits);
    if (ret != 0) {
        LOG_ERR("Failed to apply rotate settings (%d)", ret);
        return ret;
    }

    ret = iqs9151_write_u16(cfg, IQS9151_ADDR_X_RESOLUTION, cfg->resolution_x);
    if (ret != 0) {
        LOG_ERR("Failed to apply X resolution (%d)", ret);
        return ret;
    }

    ret = iqs9151_write_u16(cfg, IQS9151_ADDR_Y_RESOLUTION,
                            (uint16_t)CONFIG_INPUT_IQS9151_RESOLUTION_Y);
    if (ret != 0) {
        LOG_ERR("Failed to apply Y resolution (%d)", ret);
        return ret;
    }

    /* X Trim is the low byte, Y Trim the high byte. */
    ret = iqs9151_write_u16(cfg, IQS9151_ADDR_XY_TRIM,
                            (uint16_t)(CONFIG_INPUT_IQS9151_X_TRIM |
                                       (CONFIG_INPUT_IQS9151_Y_TRIM << 8)));
    if (ret != 0) {
        LOG_ERR("Failed to apply XY trim (%d)", ret);
        return ret;
    }

    ret = iqs9151_write_u16(cfg, IQS9151_ADDR_TRACKPAD_ATI_TARGET,
                            (uint16_t)CONFIG_INPUT_IQS9151_ATI_TARGETCOUNT);
    if (ret != 0) {
        LOG_ERR("Failed to apply ATI target (%d)", ret);
        return ret;
    }

    ret = iqs9151_write_u16(cfg, IQS9151_ADDR_XY_DYNAMIC_FILTER_BOTTOM_SPEED,
                            (uint16_t)CONFIG_INPUT_IQS9151_DYNAMIC_FILTER_BOTTOM_SPEED);
    if (ret != 0) {
        LOG_ERR("Failed to apply dynamic filter bottom speed (%d)", ret);
        return ret;
    }

    ret = iqs9151_write_u16(cfg, IQS9151_ADDR_XY_DYNAMIC_FILTER_TOP_SPEED,
                            (uint16_t)CONFIG_INPUT_IQS9151_DYNAMIC_FILTER_TOP_SPEED);
    if (ret != 0) {
        LOG_ERR("Failed to apply dynamic filter top speed (%d)", ret);
        return ret;
    }

    ret = iqs9151_i2c_write(
        cfg, IQS9151_ADDR_XY_DYNAMIC_FILTER_BOTTOM_BETA,
        (const uint8_t[]){(uint8_t)CONFIG_INPUT_IQS9151_DYNAMIC_FILTER_BOTTOM_BETA}, 1);
    if (ret != 0) {
        LOG_ERR("Failed to apply dynamic filter bottom beta (%d)", ret);
        return ret;
    }

    const struct {
        uint16_t reg;
        uint8_t value;
        uint8_t original;
    } byte_settings[] = {
        {IQS9151_ADDR_XY_DYNAMIC_FILTER_STATIC_BETA,
         CONFIG_INPUT_IQS9151_DYNAMIC_FILTER_STATIC_BETA, XY_DYNAMIC_FILTER_STATIC_FILTER_BETA},
        {IQS9151_ADDR_TRACKPAD_TOUCH_THRESHOLDS,
         CONFIG_INPUT_IQS9151_TOUCH_SET_THRESHOLD, TRACKPAD_TOUCH_SET_THRESHOLD},
        {IQS9151_ADDR_TRACKPAD_TOUCH_THRESHOLDS + 1,
         CONFIG_INPUT_IQS9151_TOUCH_CLEAR_THRESHOLD, TRACKPAD_TOUCH_CLEAR_THRESHOLD},
        {IQS9151_ADDR_ALP_THRESHOLD, CONFIG_INPUT_IQS9151_ALP_THRESHOLD, ALP_THRESHOLD},
    };
    const struct {
        uint16_t reg;
        uint16_t value;
        uint16_t original;
    } word_settings[] = {
        {IQS9151_ADDR_TAP_DISTANCE, CONFIG_INPUT_IQS9151_TAP_DISTANCE,
         TAP_DISTANCE_0 | (TAP_DISTANCE_1 << 8)},
        {IQS9151_ADDR_SWIPE_X_DISTANCE, CONFIG_INPUT_IQS9151_SWIPE_X_DISTANCE,
         SWIPE_X_DISTANCE_0 | (SWIPE_X_DISTANCE_1 << 8)},
        {IQS9151_ADDR_SWIPE_Y_DISTANCE, CONFIG_INPUT_IQS9151_SWIPE_Y_DISTANCE,
         SWIPE_Y_DISTANCE_0 | (SWIPE_Y_DISTANCE_1 << 8)},
    };

    for (size_t i = 0; i < ARRAY_SIZE(byte_settings); ++i) {
        if (byte_settings[i].value == byte_settings[i].original) {
            continue;
        }
        ret = iqs9151_i2c_write(cfg, byte_settings[i].reg, &byte_settings[i].value, 1);
        if (ret) {
            LOG_ERR("Failed to apply setting 0x%04x (%d)", byte_settings[i].reg, ret);
            return ret;
        }
    }
    for (size_t i = 0; i < ARRAY_SIZE(word_settings); ++i) {
        if (word_settings[i].value == word_settings[i].original) {
            continue;
        }
        ret = iqs9151_write_u16(cfg, word_settings[i].reg, word_settings[i].value);
        if (ret) {
            LOG_ERR("Failed to apply setting 0x%04x (%d)", word_settings[i].reg, ret);
            return ret;
        }
    }

    return 0;
}

static struct k_spinlock iqs9151_gesture_lock;

void iqs9151_gesture_config_default(struct iqs9151_gesture_config *config) {
    *config = (struct iqs9151_gesture_config){
        .one_finger_tap_enable = IS_ENABLED(CONFIG_INPUT_IQS9151_1F_TAP_ENABLE),
        .one_finger_tap_max_ms = CONFIG_INPUT_IQS9151_1F_TAP_MAX_MS,
        .one_finger_tap_move = CONFIG_INPUT_IQS9151_1F_TAP_MOVE,
        .one_finger_tapdrag_enable = IS_ENABLED(CONFIG_INPUT_IQS9151_1F_PRESSHOLD_ENABLE),
        .one_finger_tapdrag_gap_ms = CONFIG_INPUT_IQS9151_1F_TAPDRAG_GAP_MAX_MS,
        .two_finger_tap_enable = IS_ENABLED(CONFIG_INPUT_IQS9151_2F_TAP_ENABLE),
        .two_finger_tap_max_ms = CONFIG_INPUT_IQS9151_2F_TAP_MAX_MS,
        .two_finger_tap_move = CONFIG_INPUT_IQS9151_2F_TAP_MOVE,
        .two_finger_tapdrag_enable = IS_ENABLED(CONFIG_INPUT_IQS9151_2F_PRESSHOLD_ENABLE),
        .cursor_inertia_enable = IS_ENABLED(CONFIG_INPUT_IQS9151_CURSOR_INERTIA_ENABLE),
        .cursor_inertia_decay = CLAMP(CONFIG_INPUT_IQS9151_CURSOR_INERTIA_DECAY,
                                      IQS9151_GESTURE_DECAY_MIN, IQS9151_GESTURE_DECAY_MAX),
        .two_finger_scroll_enable = IS_ENABLED(CONFIG_INPUT_IQS9151_SCROLL_X_ENABLE) ||
                                    IS_ENABLED(CONFIG_INPUT_IQS9151_SCROLL_Y_ENABLE),
        .scroll_inertia_enable = IS_ENABLED(CONFIG_INPUT_IQS9151_SCROLL_INERTIA_ENABLE),
        .scroll_inertia_decay = CLAMP(CONFIG_INPUT_IQS9151_SCROLL_INERTIA_DECAY,
                                      IQS9151_GESTURE_DECAY_MIN, IQS9151_GESTURE_DECAY_MAX),
        .lift_delay_ms = CONFIG_INPUT_IQS9151_LIFT_DELAY_MS,
        .pointer_enable = true,
        .cursor_narrow_percent = CONFIG_INPUT_IQS9151_CURSOR_NARROW_PERCENT,
#ifdef CONFIG_INPUT_IQS9151_CIRCLE_SCROLL
        .circle_enable = true,
        .circle_start_deg = CONFIG_INPUT_IQS9151_CIRCLE_START_DEG,
        .circle_roundness = CONFIG_INPUT_IQS9151_CIRCLE_ROUNDNESS,
        .circle_max_ms = CONFIG_INPUT_IQS9151_CIRCLE_MAX_MS,
#else
        .circle_start_deg = 300U,
        .circle_roundness = 40U,
        .circle_max_ms = 1000U,
#endif
        .pinch_mode = IS_ENABLED(CONFIG_INPUT_IQS9151_2F_PINCH_ACTION) ? IQS9151_PINCH_MODE_ACTION
                      : IS_ENABLED(CONFIG_INPUT_IQS9151_2F_PINCH_ENABLE) ? IQS9151_PINCH_MODE_WHEEL
                                                                         : IQS9151_PINCH_MODE_OFF,
        .pinch_start = TWO_FINGER_PINCH_START_DISTANCE,
    };
}

static bool iqs9151_gesture_decay_valid(uint16_t value) {
    return value >= IQS9151_GESTURE_DECAY_MIN && value <= IQS9151_GESTURE_DECAY_MAX;
}

static bool iqs9151_gesture_value_valid(uint16_t value) {
    return value >= IQS9151_GESTURE_VALUE_MIN && value <= IQS9151_GESTURE_VALUE_MAX;
}

int iqs9151_gesture_config_get(const struct device *dev, struct iqs9151_gesture_config *config) {
    if (dev == NULL || config == NULL) {
        return -EINVAL;
    }

    const struct iqs9151_data *data = dev->data;
    k_spinlock_key_t key = k_spin_lock(&iqs9151_gesture_lock);
    *config = data->gesture;
    k_spin_unlock(&iqs9151_gesture_lock, key);
    return 0;
}

int iqs9151_gesture_config_set(const struct device *dev,
                               const struct iqs9151_gesture_config *config) {
    if (dev == NULL || config == NULL ||
        !iqs9151_gesture_value_valid(config->one_finger_tap_max_ms) ||
        !iqs9151_gesture_value_valid(config->one_finger_tap_move) ||
        !iqs9151_gesture_value_valid(config->one_finger_tapdrag_gap_ms) ||
        !iqs9151_gesture_value_valid(config->two_finger_tap_max_ms) ||
        !iqs9151_gesture_value_valid(config->two_finger_tap_move) ||
        !iqs9151_gesture_decay_valid(config->cursor_inertia_decay) ||
        !iqs9151_gesture_decay_valid(config->scroll_inertia_decay) ||
        config->lift_delay_ms > IQS9151_GESTURE_LIFT_DELAY_MAX ||
        config->cursor_narrow_percent < IQS9151_GESTURE_NARROW_PERCENT_MIN ||
        config->cursor_narrow_percent > IQS9151_GESTURE_NARROW_PERCENT_MAX ||
        config->circle_start_deg < IQS9151_GESTURE_CIRCLE_START_MIN ||
        config->circle_start_deg > IQS9151_GESTURE_CIRCLE_START_MAX ||
        config->circle_roundness > IQS9151_GESTURE_CIRCLE_ROUNDNESS_MAX ||
        config->circle_max_ms > IQS9151_GESTURE_CIRCLE_MAX_MS_MAX ||
        config->pinch_mode > IQS9151_PINCH_MODE_ACTION ||
        config->pinch_start < IQS9151_GESTURE_PINCH_START_MIN ||
        config->pinch_start > IQS9151_GESTURE_PINCH_START_MAX) {
        return -EINVAL;
    }

    struct iqs9151_data *data = dev->data;
    k_spinlock_key_t key = k_spin_lock(&iqs9151_gesture_lock);
    data->gesture = *config;
    k_spin_unlock(&iqs9151_gesture_lock, key);
    return 0;
}

#ifdef CONFIG_INPUT_IQS9151_EDGE_GESTURES
void iqs9151_edge_config_default(struct iqs9151_edge_config *config) {
    const bool enabled[IQS9151_EDGE_ZONE_COUNT] = {
        IS_ENABLED(CONFIG_INPUT_IQS9151_EDGE_LEFT_ENABLE),
        IS_ENABLED(CONFIG_INPUT_IQS9151_EDGE_RIGHT_ENABLE),
        IS_ENABLED(CONFIG_INPUT_IQS9151_EDGE_TOP_ENABLE),
        IS_ENABLED(CONFIG_INPUT_IQS9151_EDGE_BOTTOM_ENABLE),
    };

    const bool swipes[IQS9151_EDGE_ZONE_COUNT] = {
        IS_ENABLED(CONFIG_INPUT_IQS9151_EDGE_LEFT_SWIPE),
        IS_ENABLED(CONFIG_INPUT_IQS9151_EDGE_RIGHT_SWIPE),
        IS_ENABLED(CONFIG_INPUT_IQS9151_EDGE_TOP_SWIPE),
        IS_ENABLED(CONFIG_INPUT_IQS9151_EDGE_BOTTOM_SWIPE),
    };

    /* Zone order: left, right, top, bottom. */
    const uint8_t widths[IQS9151_EDGE_ZONE_COUNT] = {
        CONFIG_INPUT_IQS9151_EDGE_ZONE_PERCENT_SIDES,
        CONFIG_INPUT_IQS9151_EDGE_ZONE_PERCENT_SIDES,
        CONFIG_INPUT_IQS9151_EDGE_ZONE_PERCENT_ENDS,
        CONFIG_INPUT_IQS9151_EDGE_ZONE_PERCENT_ENDS,
    };

    for (size_t i = 0; i < IQS9151_EDGE_ZONE_COUNT; i++) {
        config->zones[i] = (struct iqs9151_edge_zone){
            .enabled = enabled[i],
            .swipe = swipes[i],
            .width_percent = widths[i],
            .from_percent = 0U,
            .to_percent = 100U,
        };
    }
    config->start_move_sides = CONFIG_INPUT_IQS9151_EDGE_START_MOVE_SIDES;
    config->start_move_ends = CONFIG_INPUT_IQS9151_EDGE_START_MOVE_ENDS;
    config->swipe_distance = CONFIG_INPUT_IQS9151_EDGE_SWIPE_DISTANCE;
}

int iqs9151_edge_config_get(const struct device *dev, struct iqs9151_edge_config *config) {
    if (dev == NULL || config == NULL) {
        return -EINVAL;
    }

    const struct iqs9151_data *data = dev->data;
    k_spinlock_key_t key = k_spin_lock(&iqs9151_gesture_lock);
    *config = data->edge_config;
    k_spin_unlock(&iqs9151_gesture_lock, key);
    return 0;
}

int iqs9151_edge_config_set(const struct device *dev, const struct iqs9151_edge_config *config) {
    if (dev == NULL || config == NULL ||
        config->start_move_sides < IQS9151_EDGE_START_MOVE_MIN ||
        config->start_move_sides > IQS9151_EDGE_START_MOVE_MAX ||
        config->start_move_ends < IQS9151_EDGE_START_MOVE_MIN ||
        config->start_move_ends > IQS9151_EDGE_START_MOVE_MAX ||
        config->swipe_distance < IQS9151_EDGE_SWIPE_DISTANCE_MIN ||
        config->swipe_distance > IQS9151_EDGE_SWIPE_DISTANCE_MAX) {
        return -EINVAL;
    }
    for (size_t i = 0; i < IQS9151_EDGE_ZONE_COUNT; i++) {
        const struct iqs9151_edge_zone *zone = &config->zones[i];
        if (zone->width_percent < IQS9151_EDGE_WIDTH_MIN ||
            zone->width_percent > IQS9151_EDGE_WIDTH_MAX || zone->to_percent > 100U ||
            zone->from_percent >= zone->to_percent) {
            return -EINVAL;
        }
    }

    struct iqs9151_data *data = dev->data;
    k_spinlock_key_t key = k_spin_lock(&iqs9151_gesture_lock);
    data->edge_config = *config;
    k_spin_unlock(&iqs9151_gesture_lock, key);
    return 0;
}
#else
void iqs9151_edge_config_default(struct iqs9151_edge_config *config) {
    memset(config, 0, sizeof(*config));
}

int iqs9151_edge_config_get(const struct device *dev, struct iqs9151_edge_config *config) {
    ARG_UNUSED(dev);
    ARG_UNUSED(config);
    return -ENOTSUP;
}

int iqs9151_edge_config_set(const struct device *dev, const struct iqs9151_edge_config *config) {
    ARG_UNUSED(dev);
    ARG_UNUSED(config);
    return -ENOTSUP;
}
#endif

int iqs9151_pad_size_get(const struct device *dev, uint8_t *rx_count, uint8_t *tx_count) {
    if (dev == NULL || rx_count == NULL || tx_count == NULL) {
        return -EINVAL;
    }

    const struct iqs9151_config *cfg = dev->config;
    if (cfg->custom_electrodes) {
        *rx_count = (uint8_t)cfg->electrodes.rx_count;
        *tx_count = (uint8_t)cfg->electrodes.tx_count;
    } else {
        /* The original PCB's counts in the built-in main configuration. */
        *rx_count = iqs9151_main_config[0x11E3U - IQS9151_MAIN_CONFIG_START];
        *tx_count = iqs9151_main_config[0x11E4U - IQS9151_MAIN_CONFIG_START];
    }
    return 0;
}

static int iqs9151_init(const struct device *dev) {
    const struct iqs9151_config *cfg = dev->config;
    struct iqs9151_data *data = dev->data;
    int ret;
    data->dev = dev;
    iqs9151_gesture_config_default(&data->gesture);
#ifdef CONFIG_INPUT_IQS9151_EDGE_GESTURES
    iqs9151_edge_config_default(&data->edge_config);
#endif
    iqs9151_edge_bounds_init(&data->edge_bounds, cfg->resolution_x);
    data->narrow_is_y = cfg->narrow_is_y;
    /* iqs9151_apply_kconfig_overrides() writes these defaults below. */
    iqs9151_touch_config_default(&data->touch_requested);
    data->touch_status.applied = data->touch_requested;
    k_work_init(&data->touch_work, iqs9151_touch_work_cb);

    LOG_DBG("Initialization Start");

    if (cfg->custom_electrodes) {
        struct iqs9151_electrode_registers electrode_check;

        ret = iqs9151_build_electrodes(&cfg->electrodes, &electrode_check);
        if (ret) {
            LOG_ERR("Invalid Rx/Tx electrode configuration");
            return ret;
        }
    }

    if (!device_is_ready(cfg->i2c.bus)) {
        LOG_ERR("I2C bus not ready");
        return -ENODEV;
    }

    if (!cfg->irq_gpio.port) {
        LOG_ERR("IRQ GPIO not defined");
        return -ENODEV;
    }
    if (!device_is_ready(cfg->irq_gpio.port)) {
        LOG_ERR("IRQ GPIO not ready");
        return -ENODEV;
    }
    ret = gpio_pin_configure_dt(&cfg->irq_gpio, GPIO_INPUT);
    if (ret) {
        return ret;
    }

    iqs9151_wait_for_ready(dev, 500);
    
    // Check Product Number
    ret = iqs9151_check_product_number(dev);
    if (ret != 0) {
        return ret;
    }

    iqs9151_wait_for_ready(dev, 500);

    // SW Reset (Show Reset wait + ACK)
    ret = iqs9151_sw_reset(dev);
    if (ret) {
        LOG_ERR("SW Reset failed (%d)", ret);
        return ret;
    }
    LOG_DBG("SW Reset complete");

    iqs9151_wait_for_ready(dev, 500);

    // ACK Reset
    ret = iqs9151_ack_reset(dev);
    if (ret) {
        LOG_ERR("Reset flag clear failed (%d)", ret);
        return ret;
    }
    LOG_DBG("ACK Reset complete");

    iqs9151_wait_for_ready(dev, 500);

    // Setup Initial Config
    ret = iqs9151_configure(dev);
    if (ret != 0) {
        LOG_ERR("Device configuration failed: %d", ret);
        return ret;
    }
    LOG_DBG("Setup Initial Config complete");

    iqs9151_wait_for_ready(dev, 100);

    ret = iqs9151_apply_kconfig_overrides(dev);
    if (ret != 0) {
        LOG_ERR("Kconfig override apply failed: %d", ret);
        return ret;
    }
    LOG_DBG("Kconfig overrides applied");

    iqs9151_wait_for_ready(dev, 100);

    // ATI
    ret = iqs9151_run_ati(cfg);
    if (ret) {
        LOG_ERR("ATI request failed (%d)", ret);
        return ret;
    }
    LOG_DBG("ATI requested");

    ret = iqs9151_wait_for_ati(dev, IQS9151_ATI_TIMEOUT_MS);
    if (ret != 0) {
        LOG_ERR("ATI failed (%d)", ret);
        return ret;
    }
    LOG_DBG("ATI complete");

    // Setup IRQ Call Back
    k_work_init(&data->work, iqs9151_work_cb);
    k_work_init_delayable(&data->one_finger_click_work, iqs9151_one_finger_click_work_cb);
    k_work_init_delayable(&data->two_finger_click_work, iqs9151_two_finger_click_work_cb);
    k_work_init_delayable(&data->three_finger_click_work, iqs9151_three_finger_click_work_cb);
    k_work_init_delayable(&data->inertia_scroll_work, iqs9151_inertia_scroll_work_cb);
    k_work_init_delayable(&data->inertia_cursor_work, iqs9151_inertia_cursor_work_cb);
    iqs9151_inertia_state_reset(&data->inertia_scroll);
    iqs9151_inertia_state_reset(&data->inertia_cursor);
    iqs9151_ema_reset(&data->scroll_ema_x_fp, &data->scroll_ema_y_fp);
    iqs9151_ema_reset(&data->cursor_ema_x_fp, &data->cursor_ema_y_fp);
    iqs9151_motion_history_reset(&data->scroll_motion_history);
    iqs9151_motion_history_reset(&data->cursor_motion_history);
    iqs9151_one_finger_reset(&data->one_finger);
    iqs9151_two_finger_reset(&data->two_finger);
    iqs9151_clear_one_finger_click_pending(data);
    iqs9151_clear_two_finger_click_pending(data);
    iqs9151_clear_three_finger_click_pending(data);
    data->two_finger_one_lead_valid = false;
    data->two_finger_tail_suppresses_cursor = false;
    data->three_finger_one_lead_valid = false;
    data->three_finger_two_lead_valid = false;
    iqs9151_three_finger_reset(data);
    data->hold_button = 0U;
    iqs9151_reset_finger_history(data);
    gpio_init_callback(&data->gpio_cb, iqs9151_gpio_cb,
                        BIT(cfg->irq_gpio.pin));
    ret = gpio_add_callback(cfg->irq_gpio.port, &data->gpio_cb);
    if (ret < 0) {
        LOG_ERR("Failed to set DR callback: %d", ret);
        return -EIO;
    }

    iqs9151_wait_for_ready(dev, 100);

    // Set Event Mode
    ret = iqs9151_set_event_mode(dev);
    if (ret) {
        LOG_ERR("Set Event Mode failed (%d)", ret);
        return ret;
    }
    LOG_DBG("Set Event Mode complete complete");

    // start IRQ
    iqs9151_set_interrupt(dev, true);
    LOG_DBG("Initialization complete");
    return 0;
}

#ifdef CONFIG_INPUT_IQS9151_TEST
size_t iqs9151_test_context_size(void) {
    return sizeof(struct iqs9151_data);
}

void iqs9151_test_context_init(void *ctx, const struct device *dev) {
    struct iqs9151_data *data = (struct iqs9151_data *)ctx;

    memset(data, 0, sizeof(*data));
    data->dev = dev;
    iqs9151_touch_config_default(&data->touch_requested);
    data->touch_status.applied = data->touch_requested;
    k_work_init(&data->touch_work, iqs9151_touch_work_cb);
    iqs9151_edge_bounds_init(&data->edge_bounds, CONFIG_INPUT_IQS9151_RESOLUTION_X > 0
                                                     ? CONFIG_INPUT_IQS9151_RESOLUTION_X
                                                     : IQS9151_LEGACY_RESOLUTION_X);
    iqs9151_gesture_config_default(&data->gesture);
#ifdef CONFIG_INPUT_IQS9151_EDGE_GESTURES
    iqs9151_edge_config_default(&data->edge_config);
#endif
    k_work_init(&data->work, iqs9151_work_cb);
    k_work_init_delayable(&data->one_finger_click_work, iqs9151_one_finger_click_work_cb);
    k_work_init_delayable(&data->two_finger_click_work, iqs9151_two_finger_click_work_cb);
    k_work_init_delayable(&data->three_finger_click_work, iqs9151_three_finger_click_work_cb);
    k_work_init_delayable(&data->inertia_scroll_work, iqs9151_inertia_scroll_work_cb);
    k_work_init_delayable(&data->inertia_cursor_work, iqs9151_inertia_cursor_work_cb);
    iqs9151_inertia_state_reset(&data->inertia_scroll);
    iqs9151_inertia_state_reset(&data->inertia_cursor);
    iqs9151_ema_reset(&data->scroll_ema_x_fp, &data->scroll_ema_y_fp);
    iqs9151_ema_reset(&data->cursor_ema_x_fp, &data->cursor_ema_y_fp);
    iqs9151_motion_history_reset(&data->scroll_motion_history);
    iqs9151_motion_history_reset(&data->cursor_motion_history);
    iqs9151_one_finger_reset(&data->one_finger);
    iqs9151_two_finger_reset(&data->two_finger);
    iqs9151_clear_one_finger_click_pending(data);
    iqs9151_clear_two_finger_click_pending(data);
    iqs9151_clear_three_finger_click_pending(data);
    data->two_finger_one_lead_valid = false;
    data->two_finger_tail_suppresses_cursor = false;
    data->three_finger_one_lead_valid = false;
    data->three_finger_two_lead_valid = false;
    iqs9151_three_finger_reset(data);
    data->hold_button = 0U;
    iqs9151_reset_finger_history(data);
}

void iqs9151_test_cancel_pending_work(void *ctx) {
    struct iqs9151_data *data = (struct iqs9151_data *)ctx;

    (void)k_work_cancel_delayable(&data->one_finger_click_work);
    (void)k_work_cancel_delayable(&data->two_finger_click_work);
    (void)k_work_cancel_delayable(&data->three_finger_click_work);
    (void)k_work_cancel_delayable(&data->inertia_scroll_work);
    (void)k_work_cancel_delayable(&data->inertia_cursor_work);
    (void)k_work_cancel(&data->work);
}

void iqs9151_test_process_frame(void *ctx,
                                const struct iqs9151_test_frame *frame,
                                int64_t now_ms) {
    struct iqs9151_data *data = (struct iqs9151_data *)ctx;
    const struct iqs9151_frame internal_frame = {
        .rel_x = frame->rel_x,
        .rel_y = frame->rel_y,
        .info_flags = frame->info_flags,
        .trackpad_flags = frame->trackpad_flags,
        .finger_count = frame->finger_count,
        .finger1_x = frame->finger1_x,
        .finger1_y = frame->finger1_y,
        .finger2_x = frame->finger2_x,
        .finger2_y = frame->finger2_y,
    };

    iqs9151_process_frame(data, &internal_frame, now_ms);
}

void iqs9151_test_set_event_hook(iqs9151_test_event_hook_t hook, void *user_data) {
    iqs9151_test_hook.hook = hook;
    iqs9151_test_hook.user_data = user_data;
}

uint16_t iqs9151_test_hold_button(const void *ctx) {
    const struct iqs9151_data *data = (const struct iqs9151_data *)ctx;

    return data->hold_button;
}

void iqs9151_test_force_hold_button(void *ctx, uint16_t button) {
    struct iqs9151_data *data = (struct iqs9151_data *)ctx;

    data->hold_button = button;
}

uint8_t iqs9151_test_prev_finger_count(const void *ctx) {
    const struct iqs9151_data *data = (const struct iqs9151_data *)ctx;

    return data->prev_frame.finger_count;
}

bool iqs9151_test_cursor_inertia_active(const void *ctx) {
    const struct iqs9151_data *data = (const struct iqs9151_data *)ctx;

    return data->inertia_cursor.active;
}

bool iqs9151_test_scroll_inertia_active(const void *ctx) {
    const struct iqs9151_data *data = (const struct iqs9151_data *)ctx;

    return data->inertia_scroll.active;
}

void iqs9151_test_set_narrow_is_y(void *ctx, bool narrow_is_y) {
    ((struct iqs9151_data *)ctx)->narrow_is_y = narrow_is_y;
}

void iqs9151_test_force_pinch_session(void *ctx, bool active) {
    struct iqs9151_data *data = (struct iqs9151_data *)ctx;

    data->two_finger.active = active;
    data->two_finger.mode = active ? IQS9151_2F_MODE_PINCH : IQS9151_2F_MODE_NONE;
    data->pinch_key = INPUT_BTN_7;
}
#endif

#define IQS9151_PROP_STORAGE_LEN(inst, prop) MAX(1, DT_INST_PROP_LEN_OR(inst, prop, 0))

/* Rotating by 90 or 270 degrees switches the axes: X then runs along the Txs. */
#define IQS9151_AXES_SWITCHED                                                                      \
    (IS_ENABLED(CONFIG_INPUT_IQS9151_ROTATE_90) || IS_ENABLED(CONFIG_INPUT_IQS9151_ROTATE_270))
#define IQS9151_X_ELECTRODES(inst)                                                                 \
    (IQS9151_AXES_SWITCHED ? DT_INST_PROP_LEN_OR(inst, tx_channels, 1)                             \
                           : DT_INST_PROP_LEN_OR(inst, rx_channels, 1))
#define IQS9151_Y_ELECTRODES(inst)                                                                 \
    (IQS9151_AXES_SWITCHED ? DT_INST_PROP_LEN_OR(inst, rx_channels, 1)                             \
                           : DT_INST_PROP_LEN_OR(inst, tx_channels, 1))

/*
 * Without a board value, X follows the pad's shape, Y x (electrodes along X) /
 * (electrodes along Y), since the electrode pitch is usually about square. The
 * built-in pad keeps its value.
 */
#define IQS9151_RESOLUTION_X(inst)                                                                 \
    (CONFIG_INPUT_IQS9151_RESOLUTION_X > 0 ? CONFIG_INPUT_IQS9151_RESOLUTION_X                     \
     : DT_INST_NODE_HAS_PROP(inst, rx_channels)                                                    \
         ? CONFIG_INPUT_IQS9151_RESOLUTION_Y * IQS9151_X_ELECTRODES(inst) /                        \
               MAX(1, IQS9151_Y_ELECTRODES(inst))                                                  \
         : IQS9151_LEGACY_RESOLUTION_X)

#define IQS9151_INIT(inst)                                                \
    BUILD_ASSERT(DT_INST_NODE_HAS_PROP(inst, rx_channels) ==                   \
                     DT_INST_NODE_HAS_PROP(inst, tx_channels),                  \
                 "rx-channels and tx-channels must be specified together");       \
    BUILD_ASSERT(DT_INST_PROP_LEN_OR(inst, rx_channels, 0) <= IQS9151_MAX_RXS, \
                 "rx-channels exceeds IQS9151 Rx limit");                    \
    BUILD_ASSERT(DT_INST_PROP_LEN_OR(inst, tx_channels, 0) <= IQS9151_MAX_TXS, \
                 "tx-channels exceeds IQS9151 Tx limit");                    \
    BUILD_ASSERT(DT_INST_PROP_LEN_OR(inst, rx_channels, 0) +                \
                     DT_INST_PROP_LEN_OR(inst, tx_channels, 0) <= IQS9151_MAX_ELECTRODES, \
                 "rx-channels + tx-channels exceeds IQS9151 electrode limit");    \
    BUILD_ASSERT(DT_INST_PROP_LEN_OR(inst, rx_channels, 0) *                \
                     DT_INST_PROP_LEN_OR(inst, tx_channels, 0) <= IQS9151_MAX_CHANNELS, \
                 "Rx * Tx exceeds IQS9151 channel limit");             \
    BUILD_ASSERT(DT_INST_PROP_LEN_OR(inst, alp_rx_channels, 0) <= IQS9151_MAX_RXS, \
                 "alp-rx-channels exceeds IQS9151 Rx limit");                \
    BUILD_ASSERT(DT_INST_PROP_LEN_OR(inst, alp_tx_channels, 0) <= IQS9151_MAX_TXS, \
                 "alp-tx-channels exceeds IQS9151 Tx limit");                \
    BUILD_ASSERT(DT_INST_PROP_LEN_OR(inst, disabled_channels, 0) <= IQS9151_MAX_CHANNELS, \
                 "disabled-channels exceeds IQS9151 channel limit");   \
    BUILD_ASSERT(DT_INST_NODE_HAS_PROP(inst, rx_channels) ||                   \
                     (!DT_INST_NODE_HAS_PROP(inst, alp_rx_channels) &&        \
                      !DT_INST_NODE_HAS_PROP(inst, alp_tx_channels) &&        \
                      !DT_INST_NODE_HAS_PROP(inst, disabled_channels)), \
                 "ALP and channel options require rx-channels and tx-channels");  \
    static const uint32_t iqs9151_rx_##inst[IQS9151_PROP_STORAGE_LEN(inst, rx_channels)] = \
        DT_INST_PROP_OR(inst, rx_channels, {0});                                \
    static const uint32_t iqs9151_tx_##inst[IQS9151_PROP_STORAGE_LEN(inst, tx_channels)] = \
        DT_INST_PROP_OR(inst, tx_channels, {0});                                \
    static const uint32_t iqs9151_alp_rx_##inst[IQS9151_PROP_STORAGE_LEN(inst, alp_rx_channels)] = \
        DT_INST_PROP_OR(inst, alp_rx_channels, {0});                            \
    static const uint32_t iqs9151_alp_tx_##inst[IQS9151_PROP_STORAGE_LEN(inst, alp_tx_channels)] = \
        DT_INST_PROP_OR(inst, alp_tx_channels, {0});                            \
    static const uint32_t iqs9151_disabled_##inst[IQS9151_PROP_STORAGE_LEN(inst, disabled_channels)] = \
        DT_INST_PROP_OR(inst, disabled_channels, {0});                    \
    static const struct iqs9151_config iqs9151_config_##inst = {    \
        .i2c = I2C_DT_SPEC_INST_GET(inst),                                      \
        .irq_gpio = GPIO_DT_SPEC_INST_GET(inst, irq_gpios),                     \
        .custom_electrodes = DT_INST_NODE_HAS_PROP(inst, rx_channels),             \
        .electrodes = {                                                       \
            .rx = iqs9151_rx_##inst,                                          \
            .rx_count = DT_INST_PROP_LEN_OR(inst, rx_channels, 0),                 \
            .tx = iqs9151_tx_##inst,                                          \
            .tx_count = DT_INST_PROP_LEN_OR(inst, tx_channels, 0),                 \
            .alp_rx = iqs9151_alp_rx_##inst,                                  \
            .alp_rx_count = DT_INST_PROP_LEN_OR(inst, alp_rx_channels, 0),         \
            .alp_tx = iqs9151_alp_tx_##inst,                                  \
            .alp_tx_count = DT_INST_PROP_LEN_OR(inst, alp_tx_channels, 0),         \
            .disabled = iqs9151_disabled_##inst,                              \
            .disabled_count = DT_INST_PROP_LEN_OR(inst, disabled_channels, 0), \
            .switch_enabled = (OTHER_SETTINGS_1 & 0x80U) != 0U,              \
        },                                                                    \
        .resolution_x = IQS9151_RESOLUTION_X(inst),                           \
        /* With equal units per millimetre, the longer range is the longer side. */ \
        .narrow_is_y = IQS9151_RESOLUTION_X(inst) > CONFIG_INPUT_IQS9151_RESOLUTION_Y, \
  };                                                                          \
  static struct iqs9151_data iqs9151_data_##inst;                 \
  DEVICE_DT_INST_DEFINE(inst, iqs9151_init, NULL,                       \
                        &iqs9151_data_##inst,                           \
                        &iqs9151_config_##inst, POST_KERNEL,            \
                        CONFIG_INPUT_IQS9151_INIT_PRIORITY, NULL);

DT_INST_FOREACH_STATUS_OKAY(IQS9151_INIT);
