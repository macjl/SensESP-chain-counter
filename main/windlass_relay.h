/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "driver/gpio.h"
#include "esp_err.h"

esp_err_t windlass_relay_start(gpio_num_t up, gpio_num_t down);
esp_err_t windlass_relay_register_web(void);
void windlass_relay_set_length(double length_m);
void windlass_relay_publish(int64_t now_us);
