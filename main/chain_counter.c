/* SPDX-License-Identifier: Apache-2.0 */
#include "chain_counter.h"

static void change_direction(chain_counter_t *counter, chain_input_t input, int64_t at_us)
{
    chain_direction_t direction = input == CHAIN_UP ? CHAIN_RAISING : CHAIN_LOWERING;
    if (counter->inputs[input].stable) {
        counter->direction = direction;
        counter->release_us = 0;
        return;
    }
    if (counter->direction != direction) {
        return;
    }

    chain_input_t other = input == CHAIN_UP ? CHAIN_DOWN : CHAIN_UP;
    if (counter->inputs[other].stable) {
        counter->direction = other == CHAIN_UP ? CHAIN_RAISING : CHAIN_LOWERING;
        counter->release_us = 0;
    } else if (counter->hold_us[input]) {
        counter->release_us = at_us + counter->hold_us[input];
    } else {
        counter->direction = CHAIN_FREE_FALL;
    }
}

void chain_counter_set_initial_levels(chain_counter_t *counter, const bool levels[CHAIN_INPUT_COUNT])
{
    for (chain_input_t i = 0; i < CHAIN_INPUT_COUNT; i++) {
        counter->inputs[i].raw = levels[i];
        counter->inputs[i].stable = levels[i];
    }
    counter->release_us = 0;
    counter->last_motion = CHAIN_STOPPED;
    counter->direction = CHAIN_FREE_FALL;
    if (levels[CHAIN_DOWN]) {
        counter->direction = CHAIN_LOWERING;
    } else if (levels[CHAIN_UP]) {
        counter->direction = CHAIN_RAISING;
    }
}

void chain_counter_advance(chain_counter_t *counter, int64_t now_us)
{
    /* Resolve debounced edges and free fall in time order. On a tie,
       expiration comes first and the commands precede Hall and reset. */
    while (true) {
        int64_t at_us = counter->release_us ? counter->release_us : INT64_MAX;
        chain_input_t next = CHAIN_INPUT_COUNT;
        for (chain_input_t i = 0; i < CHAIN_INPUT_COUNT; i++) {
            const chain_input_state_t *input = &counter->inputs[i];
            if (input->raw != input->stable && input->due_us < at_us) {
                at_us = input->due_us;
                next = i;
            }
        }
        if (at_us > now_us) {
            return;
        }
        if (next == CHAIN_INPUT_COUNT) {
            counter->direction = CHAIN_FREE_FALL;
            counter->release_us = 0;
            continue;
        }

        chain_input_state_t *input = &counter->inputs[next];
        input->stable = input->raw;
        switch (next) {
        case CHAIN_UP:
        case CHAIN_DOWN:
            change_direction(counter, next, at_us);
            break;
        case CHAIN_HALL:
            if (input->stable) {
                bool retrieving = counter->direction == CHAIN_RAISING;
                counter->length_m += retrieving ? -counter->circumference_m : counter->circumference_m;
                counter->last_pulse_us = at_us;
                counter->last_motion = retrieving ? CHAIN_RETRIEVING : CHAIN_DEPLOYING;
            }
            break;
        case CHAIN_RESET:
            if (input->stable) {
                counter->length_m = 0;
            }
            break;
        case CHAIN_INPUT_COUNT:
            break;
        }
    }
}

chain_motion_t chain_counter_motion(const chain_counter_t *counter, int64_t now_us)
{
    const int64_t motion_timeout_us = 2000000;
    return now_us - counter->last_pulse_us < motion_timeout_us
        ? counter->last_motion : CHAIN_STOPPED;
}

void chain_counter_edge(chain_counter_t *counter, chain_input_t input, bool active, int64_t at_us)
{
    chain_counter_advance(counter, at_us);
    chain_input_state_t *state = &counter->inputs[input];
    if (active != state->raw) {
        state->raw = active;
        state->due_us = at_us + state->debounce_us;
    }
}
