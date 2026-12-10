/*
 * Dynamic scaler input processor with settings-backed scale (x10).
 */

#define DT_DRV_COMPAT zmk_input_processor_dynamic_scaler

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <drivers/input_processor.h>

#if IS_ENABLED(CONFIG_SETTINGS)
#include <zephyr/settings/settings.h>
#endif

#include <dt-bindings/zmk/zip_dynamic_scale.h>
#include <zmk/zip_dynamic_scaler.h>

#include "zip_dynamic_scaler_ratio.h"

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define ZIP_DYN_SCALE_SETTINGS_PATH "zip_dynamic_scaler"
/* Each group is saved as "scale_x10_<group>"; groups 0 and 1 keep their old keys. */
#define ZIP_DYN_SCALE_SETTINGS_KEY_PREFIX "scale_x10_"
#define ZIP_DYN_SCALE_SPLIT_XY_GROUPS CONFIG_ZMK_INPUT_PROCESSOR_DYNAMIC_SCALER_SPLIT_XY_GROUPS
#define ZIP_DYN_SCALE_GROUPS                                                                       \
    (ZMK_ZIP_DYNAMIC_SCALER_FIRST_SPLIT_XY_GROUP + ZIP_DYN_SCALE_SPLIT_XY_GROUPS)

BUILD_ASSERT(ZMK_ZIP_DYNAMIC_SCALER_FIRST_SPLIT_XY_GROUP == ZDS_XY_1,
             "split cursor groups must match the dt-binding constants");

struct dyn_scaler_config {
    uint8_t type;
    uint8_t scale_group;
    size_t codes_len;
    uint16_t codes[];
};

/* Index ZDS_ALL is never a group; its slot only keeps the indexes direct. */
static atomic_t scale_x10[ZIP_DYN_SCALE_GROUPS] = {
    [0 ... ZIP_DYN_SCALE_GROUPS - 1] =
        ATOMIC_INIT(CONFIG_ZMK_INPUT_PROCESSOR_DYNAMIC_SCALER_DEFAULT_SCALE_X10)};

static uint16_t clamp_scale_x10(int32_t value) {
    if (value < CONFIG_ZMK_INPUT_PROCESSOR_DYNAMIC_SCALER_MIN_SCALE_X10) {
        return CONFIG_ZMK_INPUT_PROCESSOR_DYNAMIC_SCALER_MIN_SCALE_X10;
    }
    if (value > CONFIG_ZMK_INPUT_PROCESSOR_DYNAMIC_SCALER_MAX_SCALE_X10) {
        return CONFIG_ZMK_INPUT_PROCESSOR_DYNAMIC_SCALER_MAX_SCALE_X10;
    }
    return (uint16_t)value;
}

static bool scale_group_valid(uint8_t group) {
    return group < ZIP_DYN_SCALE_GROUPS && group != ZDS_ALL;
}

static int apply_scale_x10(struct input_event *event, uint16_t scale,
                           struct zmk_input_processor_state *state) {
    int32_t value_mul = (int32_t)event->value * (int32_t)scale;

    if (state && state->remainder) {
        value_mul += *state->remainder;
    }

    int32_t scaled = value_mul / 10;

    if (state && state->remainder) {
        *state->remainder = (int16_t)(value_mul - (scaled * 10));
    }

    event->value = (int32_t)scaled;
    return 0;
}

#if IS_ENABLED(CONFIG_SETTINGS)
static int save_scales(void) {
    int rc = 0;

    for (uint8_t group = 0; group < ZIP_DYN_SCALE_GROUPS; group++) {
        if (!scale_group_valid(group)) {
            continue;
        }
        char key[sizeof(ZIP_DYN_SCALE_SETTINGS_PATH "/" ZIP_DYN_SCALE_SETTINGS_KEY_PREFIX) + 3];
        uint16_t val = zmk_zip_dynamic_scaler_get_scale_x10(group);

        snprintf(key, sizeof(key), ZIP_DYN_SCALE_SETTINGS_PATH "/" ZIP_DYN_SCALE_SETTINGS_KEY_PREFIX
                 "%u", group);
        int ret = settings_save_one(key, &val, sizeof(val));
        if (ret < 0) {
            rc = ret;
        }
    }
    return rc;
}

#if defined(CONFIG_ZMK_SETTINGS_SAVE_DEBOUNCE)
static void save_scale_cb(struct k_work *work) {
    ARG_UNUSED(work);
    (void)save_scales();
}

K_WORK_DELAYABLE_DEFINE(scale_save_work, save_scale_cb);
#endif

static int schedule_save(void) {
#if defined(CONFIG_ZMK_SETTINGS_SAVE_DEBOUNCE)
    return k_work_reschedule(&scale_save_work, K_MSEC(CONFIG_ZMK_SETTINGS_SAVE_DEBOUNCE));
#else
    return save_scales();
#endif
}
#endif

static int set_scale_x10_internal(uint8_t group, uint16_t new_scale, bool do_save) {
    if (!scale_group_valid(group)) {
        return -EINVAL;
    }
    uint16_t clamped = clamp_scale_x10(new_scale);
    atomic_set(&scale_x10[group], (atomic_val_t)clamped);

#if IS_ENABLED(CONFIG_SETTINGS)
    if (do_save) {
        return schedule_save();
    }
#else
    ARG_UNUSED(do_save);
#endif

    return 0;
}

uint16_t zmk_zip_dynamic_scaler_get_scale_x10(uint8_t group) {
    if (!scale_group_valid(group)) {
        return CONFIG_ZMK_INPUT_PROCESSOR_DYNAMIC_SCALER_DEFAULT_SCALE_X10;
    }
    return (uint16_t)atomic_get(&scale_x10[group]);
}

int zmk_zip_dynamic_scaler_set_scale_x10(uint8_t group, uint16_t scale) {
    return set_scale_x10_internal(group, scale, true);
}

int zmk_zip_dynamic_scaler_step(uint8_t group, int delta) {
    if (!scale_group_valid(group)) {
        return -EINVAL;
    }
    int32_t next = (int32_t)zmk_zip_dynamic_scaler_get_scale_x10(group) + delta;
    return set_scale_x10_internal(group, (uint16_t)next, true);
}

int zmk_zip_dynamic_scaler_reset(uint8_t group) {
    return set_scale_x10_internal(group,
                                  CONFIG_ZMK_INPUT_PROCESSOR_DYNAMIC_SCALER_DEFAULT_SCALE_X10,
                                  true);
}

uint8_t zmk_zip_dynamic_scaler_xy_group_count(void) { return 1U + ZIP_DYN_SCALE_SPLIT_XY_GROUPS; }

uint8_t zmk_zip_dynamic_scaler_xy_group(uint8_t n) {
    return n == 0U ? ZDS_XY : (uint8_t)(ZMK_ZIP_DYNAMIC_SCALER_FIRST_SPLIT_XY_GROUP + n - 1U);
}

static int save_after_change(void) {
#if IS_ENABLED(CONFIG_SETTINGS)
    return schedule_save();
#else
    return 0;
#endif
}

int zmk_zip_dynamic_scaler_step_xy(int delta) {
    const uint16_t old_lead = zmk_zip_dynamic_scaler_get_scale_x10(ZDS_XY);
    const uint16_t new_lead = clamp_scale_x10((int32_t)old_lead + delta);

    for (uint8_t n = 1U; n < zmk_zip_dynamic_scaler_xy_group_count(); n++) {
        const uint8_t group = zmk_zip_dynamic_scaler_xy_group(n);
        const uint16_t next = zip_dynamic_scaler_follow(
            old_lead, new_lead, zmk_zip_dynamic_scaler_get_scale_x10(group),
            CONFIG_ZMK_INPUT_PROCESSOR_DYNAMIC_SCALER_MIN_SCALE_X10,
            CONFIG_ZMK_INPUT_PROCESSOR_DYNAMIC_SCALER_MAX_SCALE_X10);
        (void)set_scale_x10_internal(group, next, false);
    }
    (void)set_scale_x10_internal(ZDS_XY, new_lead, false);
    return save_after_change();
}

int zmk_zip_dynamic_scaler_set_xy(uint16_t scale) {
    for (uint8_t n = 0U; n < zmk_zip_dynamic_scaler_xy_group_count(); n++) {
        (void)set_scale_x10_internal(zmk_zip_dynamic_scaler_xy_group(n), scale, false);
    }
    return save_after_change();
}

int zmk_zip_dynamic_scaler_reset_xy(void) {
    return zmk_zip_dynamic_scaler_set_xy(CONFIG_ZMK_INPUT_PROCESSOR_DYNAMIC_SCALER_DEFAULT_SCALE_X10);
}

static int dyn_scaler_handle_event(const struct device *dev, struct input_event *event,
                                   uint32_t param1, uint32_t param2,
                                   struct zmk_input_processor_state *state) {
    ARG_UNUSED(param1);
    ARG_UNUSED(param2);

    const struct dyn_scaler_config *cfg = dev->config;

    if (event->type != cfg->type) {
        return ZMK_INPUT_PROC_CONTINUE;
    }

    for (int i = 0; i < cfg->codes_len; i++) {
        if (cfg->codes[i] == event->code) {
            return apply_scale_x10(event, zmk_zip_dynamic_scaler_get_scale_x10(cfg->scale_group),
                                   state);
        }
    }

    return ZMK_INPUT_PROC_CONTINUE;
}

static struct zmk_input_processor_driver_api dyn_scaler_driver_api = {
    .handle_event = dyn_scaler_handle_event,
};

#define DYN_SCALER_INST(n)                                                                         \
    static const struct dyn_scaler_config dyn_scaler_config_##n = {                                \
        .type = DT_INST_PROP_OR(n, type, INPUT_EV_REL),                                            \
        .scale_group = DT_INST_PROP_OR(n, scale_group, 0),                                         \
        .codes_len = DT_INST_PROP_LEN(n, codes),                                                   \
        .codes = DT_INST_PROP(n, codes),                                                           \
    };                                                                                             \
    DEVICE_DT_INST_DEFINE(n, NULL, NULL, NULL, &dyn_scaler_config_##n, POST_KERNEL,                \
                          CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &dyn_scaler_driver_api);

DT_INST_FOREACH_STATUS_OKAY(DYN_SCALER_INST)

#if IS_ENABLED(CONFIG_SETTINGS)
static int dyn_scaler_settings_set(const char *name, size_t len, settings_read_cb read_cb,
                                   void *cb_arg) {
    if (strncmp(name, ZIP_DYN_SCALE_SETTINGS_KEY_PREFIX,
                sizeof(ZIP_DYN_SCALE_SETTINGS_KEY_PREFIX) - 1) != 0) {
        return -ENOENT;
    }

    const char *digits = name + sizeof(ZIP_DYN_SCALE_SETTINGS_KEY_PREFIX) - 1;
    char *end = NULL;
    unsigned long group = strtoul(digits, &end, 10);

    if (end == digits || (*end != '\0' && *end != '/') || group > UINT8_MAX ||
        !scale_group_valid((uint8_t)group)) {
        return -ENOENT;
    }

    if (len != sizeof(uint16_t)) {
        return -EINVAL;
    }

    uint16_t val = 0;
    int rc = read_cb(cb_arg, &val, sizeof(val));
    if (rc < 0) {
        return rc;
    }

    return set_scale_x10_internal((uint8_t)group, val, false);
}

SETTINGS_STATIC_HANDLER_DEFINE(zip_dynamic_scaler, ZIP_DYN_SCALE_SETTINGS_PATH, NULL,
                               dyn_scaler_settings_set, NULL, NULL);
#endif
