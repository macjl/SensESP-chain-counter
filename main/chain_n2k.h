/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "chain_counter.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t chain_n2k_start(int tx_gpio, int rx_gpio, uint8_t windlass_id);
void chain_n2k_update(const chain_counter_t *counter, int64_t now_us);

#ifdef __cplusplus
}
#endif
