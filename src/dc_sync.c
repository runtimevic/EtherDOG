// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file dc_sync.c
 * @brief The PI loop of SOEM's ec_sync samples, as a pure function (see dc_sync.h).
 */

#include "dc_sync.h"

#include <stdio.h>

void ecat_dc_sync_reset(ecat_dc_sync_t *sync)
{
    if (sync != NULL) {
        sync->integral = 0;
        sync->last_error_ns = 0;
        sync->last_dc_time_ns = 0;
        sync->fresh = false;
    }
}

int64_t ecat_dc_sync_step(ecat_dc_sync_t *sync, int64_t dc_time_ns, int64_t cycle_ns, int64_t phase_ns)
{
    if (sync == NULL)
        return 0;
    if (dc_time_ns <= 0 || cycle_ns <= 0) {
        sync->fresh = false;
        return 0;
    }

    /* No new DC sample (no frame, or the reference clock did not answer: SOEM keeps the last
     * DCtime): the error is stale. Keep only the drift the integral learnt; integrating the stale
     * error would push the frame off its phase for as long as the bus was cut. */
    if (dc_time_ns == sync->last_dc_time_ns) {
        sync->fresh = false;
        int64_t held = -(sync->integral / 20);
        if (held > cycle_ns / 4)
            held = cycle_ns / 4;
        else if (held < -(cycle_ns / 4))
            held = -(cycle_ns / 4);
        return held;
    }
    sync->last_dc_time_ns = dc_time_ns;
    sync->fresh = true;

    /* The error: where the frame fell against its phase, folded to the nearest side of the cycle */
    int64_t delta = (dc_time_ns - phase_ns) % cycle_ns;
    if (delta > cycle_ns / 2)
        delta -= cycle_ns;
    else if (delta < -(cycle_ns / 2))
        delta += cycle_ns;
    sync->last_error_ns = delta;

    /* The integral counts the sign of the error, as ec_sync does, and learns the drift: integral / 20
     * ns per cycle. Bounded at 500 ppm of drift (the most the kernel slews the host clock), so it
     * cannot hold more than a real drift needs. A repeated DC time is no sample and does not move
     * it (above). */
    if (delta > 0)
        sync->integral++;
    else if (delta < 0)
        sync->integral--;
    const int64_t max_integral = cycle_ns / 100; /* integral / 20 <= 500 ppm of the cycle */
    if (sync->integral > max_integral)
        sync->integral = max_integral;
    else if (sync->integral < -max_integral)
        sync->integral = -max_integral;

    /* ec_sync's gains: proportional 1/100, integral 1/20; the whole correction, within a quarter cycle */
    int64_t correction = -(delta / 100) - (sync->integral / 20);
    if (correction > cycle_ns / 4)
        correction = cycle_ns / 4;
    else if (correction < -(cycle_ns / 4))
        correction = -(cycle_ns / 4);
    return correction;
}

void ecat_dc_settle_reset(ecat_dc_settle_t *settle)
{
    if (settle == NULL)
        return;
    settle->cycles = 0;
    settle->in_a_row = 0;
    settle->state = ECAT_DC_SETTLE_PENDING;
}

int64_t ecat_dc_settle_max_cycles(int64_t cycle_ns)
{
    int64_t by_time = cycle_ns > 0 ? ECAT_DC_SETTLE_MAX_NS / cycle_ns : 0;
    return by_time > ECAT_DC_SETTLE_MIN_CAP_CYCLES ? by_time : ECAT_DC_SETTLE_MIN_CAP_CYCLES;
}

ecat_dc_settle_state_t ecat_dc_settle_step(ecat_dc_settle_t *settle, int64_t error_ns, bool fresh,
                                           bool has_dc, int64_t cycle_ns)
{

    if (settle == NULL)
        return ECAT_DC_SETTLE_GAVE_UP;
    if (settle->state != ECAT_DC_SETTLE_PENDING)
        return settle->state;
    if (!has_dc) {
        settle->state = ECAT_DC_SETTLE_SETTLED;
        return settle->state;
    }

    settle->cycles++;
    int64_t e = error_ns < 0 ? -error_ns : error_ns;
    /* Only a new DC sample counts: a stale one (no frames) says nothing about the phase */
    settle->in_a_row = (fresh && e <= ECAT_DC_SYNC_SETTLED_NS) ? settle->in_a_row + 1 : 0;
    if (settle->in_a_row >= ECAT_DC_SETTLE_CYCLES)
        settle->state = ECAT_DC_SETTLE_SETTLED;
    else if (settle->cycles >= ecat_dc_settle_max_cycles(cycle_ns))
        settle->state = ECAT_DC_SETTLE_GAVE_UP;
    return settle->state;
}

int64_t ecat_dc_difference_ns(uint32_t reg)
{
    int64_t magnitude = (int64_t)(reg & 0x7FFFFFFFu);
    return (reg & 0x80000000u) ? -magnitude : magnitude;
}

void ecat_dc_difference_add(ecat_dc_difference_max_t *max, int position, uint32_t reg)
{
    int64_t ns = ecat_dc_difference_ns(reg);
    int64_t size = ns < 0 ? -ns : ns;
    int64_t largest = max->difference_ns < 0 ? -max->difference_ns : max->difference_ns;
    if (max->slaves == 0 || size > largest) {
        max->position = position;
        max->difference_ns = ns;
    }
    max->slaves++;
}

void ecat_dc_difference_text(const ecat_dc_difference_max_t *max, int unread, char *buf, size_t size)
{
    if (max->slaves == 0)
        snprintf(buf, size, "not readable on any of %d slaves", unread);
    else
        snprintf(buf, size, "largest %lld ns, slave %d (%d read, %d not)",
                 (long long)max->difference_ns, max->position, max->slaves, unread);
}
