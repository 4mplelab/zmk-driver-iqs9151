/* SPDX-License-Identifier: MIT */
#ifndef IQS9151_ELECTRODES_H_
#define IQS9151_ELECTRODES_H_

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define IQS9151_MAX_RXS 13U
#define IQS9151_MAX_TXS 22U
#define IQS9151_MAX_ELECTRODES 25U
#define IQS9151_MAX_CHANNELS 156U
#define IQS9151_MAP_SIZE 46U
#define IQS9151_DISABLE_SIZE 88U
#define IQS9151_MAIN_CONFIG_START 0x1178U

struct iqs9151_electrodes {
    const uint32_t *rx;
    size_t rx_count;
    const uint32_t *tx;
    size_t tx_count;
    const uint32_t *alp_rx;
    size_t alp_rx_count;
    const uint32_t *alp_tx;
    size_t alp_tx_count;
    const uint32_t *disabled;
    size_t disabled_count;
    bool switch_enabled;
};

struct iqs9151_electrode_registers {
    uint8_t map[IQS9151_MAP_SIZE];
    uint8_t alp_setup[4];
    uint8_t alp_tx_enable[6];
    uint8_t channel_disable[IQS9151_DISABLE_SIZE];
};

/* IQS9151 datasheet sections 2.2, 7.1, A.15, A.16 and A.22. */
static inline int iqs9151_build_electrodes(const struct iqs9151_electrodes *e,
                                           struct iqs9151_electrode_registers *out)
{
    uint16_t rx_used = 0;
    uint64_t tx_used = 0;
    uint32_t alp_rx_mask = 0;
    uint64_t alp_tx_mask = 0;
    const uint32_t *alp_rx = e->alp_rx_count ? e->alp_rx : e->rx;
    const uint32_t *alp_tx = e->alp_tx_count ? e->alp_tx : e->tx;
    size_t alp_rx_count = e->alp_rx_count ? e->alp_rx_count : e->rx_count;
    size_t alp_tx_count = e->alp_tx_count ? e->alp_tx_count : e->tx_count;

    if (!e->rx_count || !e->tx_count || e->rx_count > IQS9151_MAX_RXS ||
        e->tx_count > IQS9151_MAX_TXS ||
        e->rx_count + e->tx_count > IQS9151_MAX_ELECTRODES ||
        e->rx_count * e->tx_count > IQS9151_MAX_CHANNELS ||
        e->alp_rx_count > e->rx_count || e->alp_tx_count > e->tx_count ||
        e->disabled_count > e->rx_count * e->tx_count) {
        return -EINVAL;
    }

    memset(out, 0, sizeof(*out));
    for (size_t i = 0; i < e->rx_count; ++i) {
        uint32_t pin = e->rx[i];

        if (pin >= IQS9151_MAX_RXS || (rx_used & (1U << pin))) {
            return -EINVAL;
        }
        rx_used |= 1U << pin;
        out->map[i] = (uint8_t)pin;
    }
    for (size_t i = 0; i < e->tx_count; ++i) {
        uint32_t pin = e->tx[i];

        /* Tx13..32 are NC on IQS9151; Tx44 is reserved. */
        if (!((pin <= 12U) || (pin >= 33U && pin <= 43U) || pin == 45U) ||
            (pin == 45U && e->switch_enabled) ||
            (tx_used & (1ULL << pin)) ||
            (pin <= 12U && (rx_used & (1U << pin)))) {
            return -EINVAL;
        }
        tx_used |= 1ULL << pin;
        out->map[e->rx_count + i] = (uint8_t)pin;
    }

    for (size_t i = 0; i < alp_rx_count; ++i) {
        uint32_t pin = alp_rx[i];

        if (pin >= IQS9151_MAX_RXS || !(rx_used & (1U << pin)) ||
            (alp_rx_mask & (1U << pin))) {
            return -EINVAL;
        }
        alp_rx_mask |= 1U << pin;
    }
    for (size_t i = 0; i < alp_tx_count; ++i) {
        uint32_t pin = alp_tx[i];

        if (pin > 45U || !(tx_used & (1ULL << pin)) ||
            (alp_tx_mask & (1ULL << pin))) {
            return -EINVAL;
        }
        alp_tx_mask |= 1ULL << pin;
    }

    /* Keep the legacy ALP enable/filter/self-capacitance/shield mode (0xD0). */
    for (size_t i = 0; i < 3; ++i) {
        out->alp_setup[i] = (uint8_t)(alp_rx_mask >> (8U * i));
    }
    out->alp_setup[3] = 0xD0;
    for (size_t i = 0; i < 6; ++i) {
        out->alp_tx_enable[i] = (uint8_t)(alp_tx_mask >> (8U * i));
    }

    for (size_t i = 0; i < e->disabled_count; ++i) {
        uint32_t channel = e->disabled[i];
        uint8_t bit;

        if (channel >= e->rx_count * e->tx_count) {
            return -EINVAL;
        }
        bit = 1U << (channel % 8U);
        if (out->channel_disable[channel / 8U] & bit) {
            return -EINVAL;
        }
        out->channel_disable[channel / 8U] |= bit;
    }
    return 0;
}

static inline void iqs9151_patch_main_config(uint8_t *config,
                                             const struct iqs9151_electrodes *e,
                                             const struct iqs9151_electrode_registers *registers)
{
    config[0x11E3U - IQS9151_MAIN_CONFIG_START] = (uint8_t)e->rx_count;
    config[0x11E4U - IQS9151_MAIN_CONFIG_START] = (uint8_t)e->tx_count;
    memcpy(&config[0x11C2U - IQS9151_MAIN_CONFIG_START], registers->alp_setup,
           sizeof(registers->alp_setup));
    memcpy(&config[0x11C6U - IQS9151_MAIN_CONFIG_START], registers->alp_tx_enable,
           sizeof(registers->alp_tx_enable));
}

#endif /* IQS9151_ELECTRODES_H_ */
