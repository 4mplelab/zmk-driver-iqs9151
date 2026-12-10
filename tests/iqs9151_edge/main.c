#include "iqs9151_edge.h"

#include <assert.h>
#include <stdint.h>

int main(void) {
    const struct iqs9151_edge_bounds full = {0U, 2400U, 0U, 3200U};
    const uint8_t width = 12U;

    assert(iqs9151_edge_at(100U, 1600U, &full, width, width) == IQS9151_EDGE_LEFT);
    assert(iqs9151_edge_at(2300U, 1600U, &full, width, width) == IQS9151_EDGE_RIGHT);
    assert(iqs9151_edge_at(1200U, 100U, &full, width, width) == IQS9151_EDGE_TOP);
    assert(iqs9151_edge_at(1200U, 3100U, &full, width, width) == IQS9151_EDGE_BOTTOM);
    assert(iqs9151_edge_at(1200U, 1600U, &full, width, width) == IQS9151_EDGE_NONE);

    /* Corners use the closer edge after normalizing the unequal axes. */
    assert(iqs9151_edge_at(100U, 300U, &full, width, width) == IQS9151_EDGE_LEFT);
    assert(iqs9151_edge_at(250U, 100U, &full, width, width) == IQS9151_EDGE_TOP);
    const struct iqs9151_edge_bounds empty = {0U, 0U, 0U, 3200U};
    assert(iqs9151_edge_at(0U, 0U, &empty, width, width) == IQS9151_EDGE_NONE);

    /* Zones start at the reachable bounds; beyond them counts as on them. */
    const struct iqs9151_edge_bounds reach = {100U, 2300U, 140U, 3010U};
    assert(iqs9151_edge_at(1200U, 400U, &reach, width, 10U) == IQS9151_EDGE_TOP);
    assert(iqs9151_edge_at(1200U, 400U, &full, width, 10U) == IQS9151_EDGE_NONE);
    assert(iqs9151_edge_at(1200U, 3100U, &reach, width, 5U) == IQS9151_EDGE_BOTTOM);
    assert(iqs9151_edge_at(2400U, 1600U, &reach, width, width) == IQS9151_EDGE_RIGHT);

    /* The sides and ends have their own widths. */
    assert(iqs9151_edge_at(500U, 1600U, &full, 25U, 5U) == IQS9151_EDGE_LEFT);
    assert(iqs9151_edge_at(500U, 1600U, &full, 12U, 25U) == IQS9151_EDGE_NONE);
    assert(iqs9151_edge_at(1200U, 300U, &full, 25U, 5U) == IQS9151_EDGE_NONE);
    assert(iqs9151_edge_at(1200U, 300U, &full, 5U, 12U) == IQS9151_EDGE_TOP);

    assert(iqs9151_edge_movement_matches(IQS9151_EDGE_LEFT, 10, 90, 80));
    assert(iqs9151_edge_movement_matches(IQS9151_EDGE_RIGHT, 10, -90, 80));
    assert(iqs9151_edge_movement_matches(IQS9151_EDGE_TOP, -90, 10, 80));
    assert(!iqs9151_edge_movement_matches(IQS9151_EDGE_BOTTOM, 20, 90, 80));
    assert(!iqs9151_edge_movement_matches(IQS9151_EDGE_LEFT, 80, 80, 80));
    assert(!iqs9151_edge_movement_matches(IQS9151_EDGE_NONE, 0, 100, 80));
    return 0;
}
