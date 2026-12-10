#ifndef ZEPHYR_DRIVERS_INPUT_IQS9151_TEST_H_
#define ZEPHYR_DRIVERS_INPUT_IQS9151_TEST_H_

#include <zephyr/device.h>
#include <zephyr/kernel.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct iqs9151_test_frame {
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

enum iqs9151_test_event_type {
    IQS9151_TEST_EVENT_KEY = 0,
    IQS9151_TEST_EVENT_REL,
};

struct iqs9151_test_event {
    enum iqs9151_test_event_type type;
    const struct device *dev;
    uint16_t code;
    int32_t value;
    bool sync;
    k_timeout_t timeout;
};

typedef void (*iqs9151_test_event_hook_t)(const struct iqs9151_test_event *event,
                                          void *user_data);

#ifdef CONFIG_INPUT_IQS9151_TEST
size_t iqs9151_test_context_size(void);
void iqs9151_test_context_init(void *ctx, const struct device *dev);
void iqs9151_test_cancel_pending_work(void *ctx);
void iqs9151_test_process_frame(void *ctx,
                                const struct iqs9151_test_frame *frame,
                                int64_t now_ms);
void iqs9151_test_set_event_hook(iqs9151_test_event_hook_t hook, void *user_data);

uint16_t iqs9151_test_hold_button(const void *ctx);
void iqs9151_test_force_hold_button(void *ctx, uint16_t button);
uint8_t iqs9151_test_prev_finger_count(const void *ctx);
bool iqs9151_test_cursor_inertia_active(const void *ctx);
bool iqs9151_test_scroll_inertia_active(const void *ctx);
void iqs9151_test_force_pinch_session(void *ctx, bool active);
/* A wide pad: Y is the narrow side. */
void iqs9151_test_set_narrow_is_y(void *ctx, bool narrow_is_y);
#endif

#endif /* ZEPHYR_DRIVERS_INPUT_IQS9151_TEST_H_ */
