#include "iqs9151_edge_action_math.h"

#include <assert.h>
#include <stdint.h>

int main(void) {
    /* Sliding up a side edge (rel_y < 0) and right along the top are positive. */
    assert(iqs9151_edge_along(true, -12, false) == 12);
    assert(iqs9151_edge_along(false, 12, false) == 12);
    assert(iqs9151_edge_along(true, -12, true) == -12);

    int32_t accum = 0;
    assert(iqs9151_edge_take_steps(&accum, 70, 100U) == 0);
    assert(iqs9151_edge_take_steps(&accum, 70, 100U) == 1);
    assert(accum == 40);
    /* Turning back first uses up the remainder. */
    assert(iqs9151_edge_take_steps(&accum, -90, 100U) == 0);
    assert(accum == -50);
    assert(iqs9151_edge_take_steps(&accum, -260, 100U) == -3);
    assert(accum == -10);
    /* A zero amount never steps. */
    assert(iqs9151_edge_take_steps(&accum, 500, 0U) == 0);
    return 0;
}
