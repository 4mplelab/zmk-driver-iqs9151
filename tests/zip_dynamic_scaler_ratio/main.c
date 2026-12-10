#include "zip_dynamic_scaler_ratio.h"

#include <assert.h>
#include <stdint.h>

int main(void) {
    const uint16_t min = 2U;
    const uint16_t max = 50U;

    /* A half at 1.4x follows ZDS_XY going 1.0x -> 1.1x by the same ratio. */
    assert(zip_dynamic_scaler_follow(10U, 11U, 14U, min, max) == 15U);
    assert(zip_dynamic_scaler_follow(10U, 9U, 14U, min, max) == 13U);
    /* Equal speeds stay equal. */
    assert(zip_dynamic_scaler_follow(10U, 11U, 10U, min, max) == 11U);
    /* Nothing moves when ZDS_XY is already at a limit. */
    assert(zip_dynamic_scaler_follow(50U, 50U, 30U, min, max) == 30U);
    /* Results stay within the configured range. */
    assert(zip_dynamic_scaler_follow(10U, 20U, 40U, min, max) == 50U);
    assert(zip_dynamic_scaler_follow(10U, 2U, 5U, min, max) == 2U);
    /* A zero lead cannot give a ratio, so the half takes the new value. */
    assert(zip_dynamic_scaler_follow(0U, 12U, 30U, min, max) == 12U);
    return 0;
}
