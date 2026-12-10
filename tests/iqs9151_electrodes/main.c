/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "../../drivers/input/iqs9151_electrodes.h"
#include "../../drivers/input/iqs9151_init.h"

int main(void)
{
    /* The no-map path still uses the original settings header. */
    assert(TRACKPAD_SETTINGS_0_1 == 12 && TRACKPAD_SETTINGS_1_0 == 13);
    assert(ALP_SETUP_0 == 0xFF && ALP_SETUP_1 == 0x1F && ALP_SETUP_3 == 0xD0);
    assert(TPCHANNELDISABLE_0 == 1 && TPCHANNELDISABLE_48 == 1);

    uint32_t rx[] = {3, 0, 11, 12};
    uint32_t tx[] = {7, 6, 5, 2, 45, 42, 36};
    uint32_t disabled[] = {0, 27};
    struct iqs9151_electrodes e = {
        .rx = rx, .rx_count = 4, .tx = tx, .tx_count = 7,
    };
    struct iqs9151_electrode_registers out;
    const uint8_t expected_map[] = {3, 0, 11, 12, 7, 6, 5, 2, 45, 42, 36};
    const uint8_t expected_alp_tx[] = {0xE4, 0, 0, 0, 0x10, 0x24};

    assert(iqs9151_build_electrodes(&e, &out) == 0);
    assert(memcmp(out.map, expected_map, sizeof(expected_map)) == 0);
    assert(out.map[11] == 0 && out.map[45] == 0);
    assert(out.alp_setup[0] == 0x09 && out.alp_setup[1] == 0x18);
    assert(out.alp_setup[2] == 0 && out.alp_setup[3] == 0xD0);
    assert(memcmp(out.alp_tx_enable, expected_alp_tx, sizeof(expected_alp_tx)) == 0);
    uint8_t main_config[0x11F6 - IQS9151_MAIN_CONFIG_START] = {0};
    iqs9151_patch_main_config(main_config, &e, &out);
    assert(main_config[0x11E3 - IQS9151_MAIN_CONFIG_START] == 4);
    assert(main_config[0x11E4 - IQS9151_MAIN_CONFIG_START] == 7);
    assert(memcmp(&main_config[0x11C2 - IQS9151_MAIN_CONFIG_START], out.alp_setup, 4) == 0);
    assert(memcmp(&main_config[0x11C6 - IQS9151_MAIN_CONFIG_START], out.alp_tx_enable, 6) == 0);
    for (size_t i = 0; i < sizeof(out.channel_disable); ++i) {
        assert(out.channel_disable[i] == 0);
    }

    e.disabled = disabled;
    e.disabled_count = 2;
    assert(iqs9151_build_electrodes(&e, &out) == 0);
    assert(out.channel_disable[0] == 0x01 && out.channel_disable[3] == 0x08);
    disabled[1] = 0;
    assert(iqs9151_build_electrodes(&e, &out) == -EINVAL);
    disabled[1] = 28;
    assert(iqs9151_build_electrodes(&e, &out) == -EINVAL);
    e.disabled_count = 0;

    rx[1] = 3;
    assert(iqs9151_build_electrodes(&e, &out) == -EINVAL);
    rx[1] = 0;
    tx[0] = 3; /* Rx3 shares the same physical pin as Tx3. */
    assert(iqs9151_build_electrodes(&e, &out) == -EINVAL);
    tx[0] = 7;
    e.switch_enabled = true;
    assert(iqs9151_build_electrodes(&e, &out) == -EINVAL);
    e.switch_enabled = false;
    tx[1] = 7;
    assert(iqs9151_build_electrodes(&e, &out) == -EINVAL);
    tx[1] = 6;
    tx[0] = 44; /* Reserved in the mapping register. */
    assert(iqs9151_build_electrodes(&e, &out) == -EINVAL);
    tx[0] = 14; /* NC on IQS9151. */
    assert(iqs9151_build_electrodes(&e, &out) == -EINVAL);
    tx[0] = 7;
    rx[0] = 13;
    assert(iqs9151_build_electrodes(&e, &out) == -EINVAL);
    rx[0] = 3;
    e.rx_count = 0;
    assert(iqs9151_build_electrodes(&e, &out) == -EINVAL);
    e.rx_count = 4;

    uint32_t alp_rx[] = {0, 12};
    uint32_t alp_tx[] = {7, 45};
    e.alp_rx = alp_rx;
    e.alp_rx_count = 2;
    e.alp_tx = alp_tx;
    e.alp_tx_count = 2;
    assert(iqs9151_build_electrodes(&e, &out) == 0);
    assert(out.alp_setup[0] == 1 && out.alp_setup[1] == 0x10);
    assert(out.alp_tx_enable[0] == 0x80 && out.alp_tx_enable[5] == 0x20);
    alp_rx[0] = 5;
    assert(iqs9151_build_electrodes(&e, &out) == -EINVAL);
    alp_rx[0] = 0;
    alp_tx[0] = 41;
    assert(iqs9151_build_electrodes(&e, &out) == -EINVAL);

    e.alp_rx_count = e.alp_tx_count = 0;
    e.tx_count = 22;
    assert(iqs9151_build_electrodes(&e, &out) == -EINVAL);
    e.tx_count = 7;
    e.rx_count = 14;
    assert(iqs9151_build_electrodes(&e, &out) == -EINVAL);
    return 0;
}
