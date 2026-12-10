#pragma once

#include <stdint.h>

/*
 * Groups: ZDS_XY (0) and ZDS_SC (1) from <dt-bindings/zmk/zip_dynamic_scale.h>,
 * plus ZDS_XY_1.. (3..) for the cursor of further split halves, as many as
 * CONFIG_ZMK_INPUT_PROCESSOR_DYNAMIC_SCALER_SPLIT_XY_GROUPS. 2 is ZDS_ALL and
 * never a group.
 */
#define ZMK_ZIP_DYNAMIC_SCALER_FIRST_SPLIT_XY_GROUP 3

uint16_t zmk_zip_dynamic_scaler_get_scale_x10(uint8_t group);
int zmk_zip_dynamic_scaler_set_scale_x10(uint8_t group, uint16_t scale_x10);
int zmk_zip_dynamic_scaler_step(uint8_t group, int delta);
int zmk_zip_dynamic_scaler_reset(uint8_t group);

/* Number of cursor groups: ZDS_XY plus the split half groups. */
uint8_t zmk_zip_dynamic_scaler_xy_group_count(void);
/* The n-th cursor group: 0 is ZDS_XY, then ZDS_XY_1, ZDS_XY_2, ... */
uint8_t zmk_zip_dynamic_scaler_xy_group(uint8_t n);

/*
 * Change every cursor group at once. ZDS_XY steps by `delta` and the split
 * half groups follow by the same ratio, so their speed relative to ZDS_XY is
 * kept.
 */
int zmk_zip_dynamic_scaler_step_xy(int delta);
int zmk_zip_dynamic_scaler_set_xy(uint16_t scale_x10);
int zmk_zip_dynamic_scaler_reset_xy(void);
