/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    WINDLASS_OFF,
    WINDLASS_UP,
    WINDLASS_DOWN,
} windlass_output_t;

typedef struct {
    windlass_output_t output;
    uint32_t epoch;
    int64_t until_ms;
    int64_t reverse_after_ms;
} windlass_control_t;

void windlass_control_stop(windlass_control_t *control, int64_t now_ms);
void windlass_control_expire(windlass_control_t *control, int64_t now_ms);
bool windlass_control_request(windlass_control_t *control, windlass_output_t output,
                              uint32_t epoch, int64_t until_ms, int64_t now_ms);
