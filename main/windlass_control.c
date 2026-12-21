/* SPDX-License-Identifier: Apache-2.0 */
#include "windlass_control.h"

#define LEASE_MAX_MS 750
#define REVERSAL_PAUSE_MS 250

void windlass_control_stop(windlass_control_t *control, int64_t now_ms)
{
    if (control->output != WINDLASS_OFF) {
        control->reverse_after_ms = now_ms + REVERSAL_PAUSE_MS;
    }
    control->output = WINDLASS_OFF;
    control->until_ms = 0;
    ++control->epoch;
}

void windlass_control_expire(windlass_control_t *control, int64_t now_ms)
{
    if (control->output != WINDLASS_OFF && now_ms >= control->until_ms) {
        windlass_control_stop(control, now_ms);
    }
}

bool windlass_control_request(windlass_control_t *control, windlass_output_t output,
                              uint32_t epoch, int64_t until_ms, int64_t now_ms)
{
    windlass_control_expire(control, now_ms);
    if (output == WINDLASS_OFF) {
        windlass_control_stop(control, now_ms);
        return true;
    }
    if ((output != WINDLASS_UP && output != WINDLASS_DOWN) ||
        epoch != control->epoch || until_ms <= now_ms || until_ms - now_ms > LEASE_MAX_MS ||
        until_ms <= control->until_ms || now_ms < control->reverse_after_ms) {
        return false;
    }
    if (control->output != WINDLASS_OFF && control->output != output) {
        windlass_control_stop(control, now_ms);
        return false;
    }
    control->output = output;
    control->until_ms = until_ms;
    return true;
}
