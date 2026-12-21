/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "chain_counter.h"
#include "N2kMsg.h"

constexpr unsigned long windlass_status_pgn = 128777;

tN2kMsg windlass_status(uint8_t windlass_id, double length_m, chain_motion_t motion);
