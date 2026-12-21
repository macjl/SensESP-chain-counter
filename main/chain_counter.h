/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CHAIN_UP,
    CHAIN_DOWN,
    CHAIN_HALL,
    CHAIN_RESET,
    CHAIN_INPUT_COUNT,
} chain_input_t;

typedef enum {
    CHAIN_FREE_FALL,
    CHAIN_RAISING,
    CHAIN_LOWERING,
} chain_direction_t;

typedef enum {
    CHAIN_STOPPED,
    CHAIN_DEPLOYING,
    CHAIN_RETRIEVING,
} chain_motion_t;

typedef struct {
    bool raw;
    bool stable;
    int64_t debounce_us;
    int64_t due_us;
} chain_input_state_t;

typedef struct {
    chain_input_state_t inputs[CHAIN_INPUT_COUNT];
    double circumference_m;
    double length_m;
    int64_t hold_us[2];
    int64_t release_us;
    chain_direction_t direction;
    int64_t last_pulse_us;
    chain_motion_t last_motion;
} chain_counter_t;

/* A Hall or reset input already active at boot must first return inactive. */
void chain_counter_set_initial_levels(chain_counter_t *counter, const bool levels[CHAIN_INPUT_COUNT]);

/* Pass edges in time order. Advance the clock when there are no older edges queued. */
void chain_counter_edge(chain_counter_t *counter, chain_input_t input, bool active, int64_t at_us);
void chain_counter_advance(chain_counter_t *counter, int64_t now_us);

/* Motion comes from confirmed Hall edges, including in free fall. */
chain_motion_t chain_counter_motion(const chain_counter_t *counter, int64_t now_us);

#ifdef __cplusplus
}
#endif
