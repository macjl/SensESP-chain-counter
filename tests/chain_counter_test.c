/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>

#include "chain_counter.h"

#define MS(value) (1000LL * (value))

static chain_counter_t make_counter(double start_m)
{
    chain_counter_t counter = {
        .circumference_m = 0.25,
        .length_m = start_m,
        .hold_us = { MS(2000), MS(500) },
    };
    for (chain_input_t i = 0; i < CHAIN_INPUT_COUNT; i++) {
        counter.inputs[i].debounce_us = MS(15);
    }
    return counter;
}

static void pulse(chain_counter_t *counter, int64_t at_ms)
{
    chain_counter_edge(counter, CHAIN_HALL, true, MS(at_ms));
    chain_counter_edge(counter, CHAIN_HALL, false, MS(at_ms + 25));
    chain_counter_advance(counter, MS(at_ms + 40));
}

static void test_counter_and_debounce(void)
{
    chain_counter_t counter = make_counter(12.5);

    chain_counter_edge(&counter, CHAIN_HALL, true, MS(1));
    chain_counter_edge(&counter, CHAIN_HALL, false, MS(5));
    chain_counter_advance(&counter, MS(20));
    assert(counter.length_m == 12.5);

    chain_counter_edge(&counter, CHAIN_HALL, true, MS(30));
    chain_counter_edge(&counter, CHAIN_HALL, true, MS(35));
    chain_counter_advance(&counter, MS(45));
    assert(counter.length_m == 12.75);

    /* A short inactive bounce does not re-arm the rising edge. */
    chain_counter_edge(&counter, CHAIN_HALL, false, MS(50));
    chain_counter_edge(&counter, CHAIN_HALL, true, MS(55));
    chain_counter_advance(&counter, MS(80));
    assert(counter.length_m == 12.75);

    chain_counter_edge(&counter, CHAIN_HALL, false, MS(90));
    pulse(&counter, 120);
    assert(counter.length_m == 13.0);

    chain_counter_edge(&counter, CHAIN_RESET, true, MS(190));
    chain_counter_advance(&counter, MS(205));
    assert(counter.length_m == 0.0);
    pulse(&counter, 250);
    assert(counter.length_m == 0.25);
}

static void test_reverse_and_independent_delays(void)
{
    chain_counter_t counter = make_counter(10);

    chain_counter_edge(&counter, CHAIN_UP, true, MS(20));
    pulse(&counter, 42);
    assert(counter.direction == CHAIN_RAISING);
    assert(counter.length_m == 9.75);

    chain_counter_edge(&counter, CHAIN_UP, false, MS(90));
    pulse(&counter, 120);
    assert(counter.length_m == 9.5);

    chain_counter_edge(&counter, CHAIN_DOWN, true, MS(200));
    pulse(&counter, 222);
    chain_counter_edge(&counter, CHAIN_DOWN, false, MS(300));
    chain_counter_advance(&counter, MS(814));
    assert(counter.direction == CHAIN_LOWERING);
    chain_counter_advance(&counter, MS(815));
    assert(counter.direction == CHAIN_FREE_FALL);
    pulse(&counter, 820);
    assert(counter.length_m == 10.0);

    chain_counter_edge(&counter, CHAIN_UP, true, MS(900));
    chain_counter_edge(&counter, CHAIN_UP, false, MS(950));
    pulse(&counter, 2910);
    assert(counter.direction == CHAIN_RAISING);
    chain_counter_advance(&counter, MS(2965));
    assert(counter.direction == CHAIN_FREE_FALL);
    assert(counter.length_m == 9.75);
}

static void test_overlapping_commands_and_held_inputs(void)
{
    chain_counter_t counter = make_counter(4);
    const bool levels[CHAIN_INPUT_COUNT] = {
        [CHAIN_UP] = true, [CHAIN_HALL] = true, [CHAIN_RESET] = true,
    };
    chain_counter_set_initial_levels(&counter, levels);
    chain_counter_advance(&counter, MS(100));
    assert(counter.direction == CHAIN_RAISING);
    assert(counter.length_m == 4.0);

    chain_counter_edge(&counter, CHAIN_HALL, false, MS(110));
    pulse(&counter, 130);
    assert(counter.length_m == 3.75);

    chain_counter_edge(&counter, CHAIN_DOWN, true, MS(180));
    pulse(&counter, 200);
    assert(counter.direction == CHAIN_LOWERING);
    assert(counter.length_m == 4.0);

    chain_counter_edge(&counter, CHAIN_DOWN, false, MS(250));
    pulse(&counter, 270);
    assert(counter.direction == CHAIN_RAISING);
    assert(counter.length_m == 3.75);
}

static void test_order_when_processing_late(void)
{
    chain_counter_t counter = make_counter(0);
    counter.inputs[CHAIN_UP].debounce_us = MS(30);
    counter.inputs[CHAIN_HALL].debounce_us = MS(5);
    chain_counter_edge(&counter, CHAIN_UP, true, MS(10));
    chain_counter_edge(&counter, CHAIN_HALL, true, MS(20));
    chain_counter_advance(&counter, MS(50));
    assert(counter.direction == CHAIN_RAISING);
    assert(counter.length_m == 0.25);

    counter.hold_us[CHAIN_UP] = 0;
    chain_counter_edge(&counter, CHAIN_UP, false, MS(60));
    chain_counter_advance(&counter, MS(90));
    assert(counter.direction == CHAIN_FREE_FALL);
}

static void test_motion_follows_confirmed_hall_pulses(void)
{
    chain_counter_t counter = make_counter(10.0);
    chain_counter_edge(&counter, CHAIN_UP, true, MS(20));
    chain_counter_advance(&counter, MS(35));
    assert(counter.direction == CHAIN_RAISING);
    assert(chain_counter_motion(&counter, MS(35)) == CHAIN_STOPPED);

    pulse(&counter, 100);
    assert(chain_counter_motion(&counter, MS(2114)) == CHAIN_RETRIEVING);
    assert(chain_counter_motion(&counter, MS(2115)) == CHAIN_STOPPED);

    chain_counter_edge(&counter, CHAIN_UP, false, MS(2200));
    chain_counter_advance(&counter, MS(4215));
    assert(counter.direction == CHAIN_FREE_FALL);
    pulse(&counter, 4300);
    assert(chain_counter_motion(&counter, MS(4340)) == CHAIN_DEPLOYING);
}

int main(void)
{
    test_counter_and_debounce();
    test_reverse_and_independent_delays();
    test_overlapping_commands_and_held_inputs();
    test_order_when_processing_late();
    test_motion_follows_confirmed_hall_pulses();
}
