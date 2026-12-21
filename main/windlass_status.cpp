/* SPDX-License-Identifier: Apache-2.0 */
#include "windlass_status.h"

#include "N2kMessages.h"

tN2kMsg windlass_status(uint8_t windlass_id, double length_m, chain_motion_t motion)
{
    static constexpr tN2kWindlassMotionStates states[] = {
        N2kDD480_WindlassStopped,
        N2kDD480_DeploymentOccurring,
        N2kDD480_RetrievalOccurring,
    };
    constexpr double max_rode_m = 6553.2;
    const double rode_m = length_m >= 0.0 && length_m <= max_rode_m ? length_m : N2kDoubleNA;

    tN2kMsg message;
    SetN2kPGN128777(message, 0xff, windlass_id, rode_m, N2kDoubleNA,
                    states[motion], N2kDD481_ChainPresentlyDetected);
    return message;
}
