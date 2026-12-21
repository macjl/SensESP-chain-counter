/* SPDX-License-Identifier: Apache-2.0 */
#include <cassert>
#include <limits>

#include "windlass_status.h"

static void test_windlass_frame()
{
    const tN2kMsg frame = windlass_status(7, 12.5, CHAIN_RETRIEVING);
    assert(frame.PGN == 128777);
    assert(frame.Priority == 2);
    assert(frame.DataLen == 8);
    assert(frame.Data[0] == 0xff && frame.Data[1] == 7);
    assert(frame.Data[2] == 0xf2);
    assert(frame.Data[3] == 0x7d && frame.Data[4] == 0);
    assert(frame.Data[5] == 0xff && frame.Data[6] == 0xff);
    assert(frame.Data[7] == 0x03);

    const tN2kMsg deployment = windlass_status(0, 0.25, CHAIN_DEPLOYING);
    assert(deployment.Data[2] == 0xf1);
    assert(deployment.Data[3] == 3 && deployment.Data[4] == 0);
    const tN2kMsg stopped = windlass_status(0, 0.0, CHAIN_STOPPED);
    assert(stopped.Data[2] == 0xf0);
    assert(stopped.Data[3] == 0 && stopped.Data[4] == 0);
}

static void test_out_of_range_length()
{
    const double invalid[] = {-0.25, 6553.3, std::numeric_limits<double>::quiet_NaN()};
    for (double length : invalid) {
        const tN2kMsg frame = windlass_status(0, length, CHAIN_STOPPED);
        assert(frame.Data[3] == 0xff && frame.Data[4] == 0xff);
    }
    const tN2kMsg max = windlass_status(0, 6553.2, CHAIN_STOPPED);
    assert(max.Data[3] == 0xfc && max.Data[4] == 0xff);
}

int main()
{
    test_windlass_frame();
    test_out_of_range_length();
}
