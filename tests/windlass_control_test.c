/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>

#include "windlass_control.h"

static void test_only_fresh_commands_can_extend_a_lease(void)
{
    windlass_control_t control = { .epoch = 20 };
    assert(!windlass_control_request(&control, WINDLASS_UP, 19, 1600, 1000));
    assert(!windlass_control_request(&control, WINDLASS_UP, 20, 1000, 1000));
    assert(!windlass_control_request(&control, WINDLASS_UP, 20, 1751, 1000));
    assert(control.output == WINDLASS_OFF);

    assert(windlass_control_request(&control, WINDLASS_UP, 20, 1600, 1000));
    assert(control.output == WINDLASS_UP);
    assert(!windlass_control_request(&control, WINDLASS_UP, 20, 1600, 1100));
    assert(control.until_ms == 1600);
    assert(windlass_control_request(&control, WINDLASS_UP, 20, 1800, 1200));

    windlass_control_expire(&control, 1799);
    assert(control.output == WINDLASS_UP);
    windlass_control_expire(&control, 1800);
    assert(control.output == WINDLASS_OFF);
    assert(control.epoch == 21);
    assert(!windlass_control_request(&control, WINDLASS_UP, 20, 2300, 1900));
}

static void test_reversal_opens_both_relays_and_requires_a_new_command(void)
{
    windlass_control_t control = { .epoch = 50 };
    assert(windlass_control_request(&control, WINDLASS_UP, 50, 1600, 1000));

    assert(!windlass_control_request(&control, WINDLASS_DOWN, 50, 1700, 1100));
    assert(control.output == WINDLASS_OFF);
    assert(control.epoch == 51);

    assert(!windlass_control_request(&control, WINDLASS_DOWN, 50, 1900, 1350));
    assert(!windlass_control_request(&control, WINDLASS_DOWN, 51, 1900, 1349));
    assert(windlass_control_request(&control, WINDLASS_DOWN, 51, 1900, 1350));
    assert(control.output == WINDLASS_DOWN);
}

static void test_stop_remains_available_and_revokes_in_flight_requests(void)
{
    windlass_control_t control = { .epoch = 70 };
    assert(windlass_control_request(&control, WINDLASS_DOWN, 70, 1600, 1000));
    assert(windlass_control_request(&control, WINDLASS_OFF, 0, 0, 1050));
    assert(control.output == WINDLASS_OFF);
    assert(!windlass_control_request(&control, WINDLASS_DOWN, 70, 1900, 1300));

    windlass_control_stop(&control, 1320);
    assert(!windlass_control_request(&control, WINDLASS_UP, 71, 1900, 1320));
    assert(control.output == WINDLASS_OFF);
}

int main(void)
{
    test_only_fresh_commands_can_extend_a_lease();
    test_reversal_opens_both_relays_and_requires_a_new_command();
    test_stop_remains_available_and_revokes_in_flight_requests();
}
