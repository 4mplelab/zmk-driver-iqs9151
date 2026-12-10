#pragma once

#include <zephyr/device.h>

#include <stdbool.h>
#include <stdint.h>

/*
 * Touch sensitivity that can change at runtime.
 *
 * touch_set / touch_clear are the Touch Set/Clear Threshold Multipliers
 * (0x11CC/0x11CD): a channel counts as touched when its count rises above
 * reference x (1 + value / 128), so a smaller value is more sensitive. Clear
 * must not be above set.
 *
 * ati_target is the Trackpad ATI Target (0x1196). Sensitivity grows with the
 * target, but every change runs the trackpad ATI again (about 0.3 s without
 * output). Keep the finger off the pad while it runs.
 *
 * Defaults are CONFIG_INPUT_IQS9151_TOUCH_SET_THRESHOLD, _TOUCH_CLEAR_THRESHOLD
 * and _ATI_TARGETCOUNT. The device keeps nothing over a reset, so callers that
 * store their own values apply them again after every boot; values equal to the
 * current ones cost nothing.
 */
#define IQS9151_TOUCH_THRESHOLD_MIN 1
#define IQS9151_TOUCH_THRESHOLD_MAX 255
#define IQS9151_TOUCH_ATI_TARGET_MIN 100
#define IQS9151_TOUCH_ATI_TARGET_MAX 1000
/* ATI Compensation is a 10-bit value; at this value it has no room left. */
#define IQS9151_TOUCH_COMPENSATION_MAX 1023

struct iqs9151_touch_config {
    uint8_t touch_set;
    uint8_t touch_clear;
    uint16_t ati_target;
};

enum iqs9151_touch_ati_state {
    /* No ATI has run since start-up. */
    IQS9151_TOUCH_ATI_NONE = 0,
    /* A new target is waiting for or running its ATI. */
    IQS9151_TOUCH_ATI_RUNNING,
    IQS9151_TOUCH_ATI_OK,
    /* The device reported TP ATI Error: the target cannot be reached. */
    IQS9151_TOUCH_ATI_ERROR,
    /* The device did not answer or finish in time. */
    IQS9151_TOUCH_ATI_FAILED,
};

struct iqs9151_touch_status {
    /* What the device runs now (pending values are not included). */
    struct iqs9151_touch_config applied;
    /* enum iqs9151_touch_ati_state of the last ATI started at runtime. */
    uint8_t ati_state;
    /* Highest ATI Compensation after the last runtime ATI, 0 if unknown. */
    uint16_t compensation_max;
    /* Counts each finished runtime change. */
    uint16_t seq;
};

/*
 * The finger's signal while monitoring is on: the largest rise of a channel's
 * count over its reference, in 1/1000 of the reference. Compare it with
 * touch_set x 1000 / 128.
 */
struct iqs9151_touch_signal {
    bool touching;
    uint16_t peak_permille;
    /*
     * Finger 1, and the range the finger reaches (the edge bounds when edge
     * gestures are on, else the resolution).
     */
    uint16_t x;
    uint16_t y;
    uint16_t min_x;
    uint16_t max_x;
    uint16_t min_y;
    uint16_t max_y;
    /* Counts each new sample; 0 means none yet. */
    uint16_t seq;
};

void iqs9151_touch_config_default(struct iqs9151_touch_config *config);
int iqs9151_touch_config_get(const struct device *dev, struct iqs9151_touch_config *config);
/*
 * Queues the change for the device; returns before it is written. Watch
 * iqs9151_touch_status_get() for the ATI result.
 */
int iqs9151_touch_config_set(const struct device *dev, const struct iqs9151_touch_config *config);
int iqs9151_touch_status_get(const struct device *dev, struct iqs9151_touch_status *status);

/*
 * Reads the channel counts while a finger is down, for the next duration_ms.
 * Call again before it ends to keep it on. While it is on the pad reports
 * fewer frames, since each sample adds two reads.
 */
int iqs9151_touch_signal_monitor(const struct device *dev, uint16_t duration_ms);
int iqs9151_touch_signal_get(const struct device *dev, struct iqs9151_touch_signal *signal);
