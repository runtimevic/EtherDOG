// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

#include "interp.h"

#include <stddef.h>

int32_t ecat_i32_from_u32(uint32_t u)
{
    if (u <= (uint32_t)INT32_MAX)
        return (int32_t)u;
    /* u - 2^32, computed without converting an out-of-range value to int32_t (INT31-C) */
    return -(int32_t)(UINT32_MAX - u) - 1;
}

uint32_t ecat_interp_ramp_cycles(uint32_t sample_period_us, uint32_t cycle_us, uint32_t extra_cycles)
{
    if (cycle_us == 0)
        return 0;
    uint32_t n = (uint32_t)(((uint64_t)sample_period_us + cycle_us / 2u) / cycle_us);
    if (n == 0)
        n = 1;
    return n + extra_cycles;
}

/* The output @p step cycles into a ramp of @p n from s->from to s->target, on the short arc. */
static uint32_t ramp_point(const ecat_interp_t *s, uint32_t step, uint32_t n)
{
    int64_t span = ecat_i32_from_u32(s->target - s->from);
    int64_t done = span * (int64_t)step / (int64_t)n; /* |done| <= |span| < 2^31 */
    return s->from + (uint32_t)done;                   /* modulo 2^32, no signed overflow */
}

/* One cycle of the running ramp; returns true (the output is always written while active). */
static bool advance(ecat_interp_t *s, uint32_t n_ramp, uint32_t *out)
{
    if (s->step < n_ramp) {
        s->step++;
        s->out = ramp_point(s, s->step, n_ramp);
        s->held_run = 0;
    } else if (s->held_run < UINT32_MAX) {
        s->held_run++;
    }
    *out = s->out;
    return true;
}

/* A new sample of an active entry: measure the client's timing, then start the next ramp. */
static void count_sample(const ecat_interp_t *s, uint32_t n_ramp, ecat_interp_stats_t *stats)
{
    if (stats == NULL)
        return;
    stats->samples++;
    if ((uint64_t)s->since >= 2u * (uint64_t)n_ramp)
        return; /* a new movement after a standstill */
    stats->stall_cycles += s->held_run;
    if (s->since < stats->interval_min)
        stats->interval_min = s->since;
    if (s->since > stats->interval_max)
        stats->interval_max = s->since;
}

bool ecat_interp_step(ecat_interp_t *s, ecat_out_event_t ev, uint32_t v, uint32_t n_ramp,
                      bool exchange_ok, uint32_t *out, ecat_interp_stats_t *stats)
{
    if (n_ramp == 0)
        n_ramp = 1;
    if (s->active && s->since < UINT32_MAX)
        s->since++;

    switch (ev) {
    case ECAT_OUT_ZEROED:
        /* The region is zero. Only once a good exchange carried the zeros (controlword 0, the
         * drive disabled) may the next sample pass through unramped: that takes two zero cycles,
         * the first one delivered. A single one is followed by a ramp from the last output. */
        if (s->active) {
            if (s->zero_pending && exchange_ok) {
                s->active = false;
                s->zero_pending = false;
            } else {
                s->zero_pending = true;
            }
        }
        return false;

    case ECAT_OUT_NEW_VALID:
        if (!s->active) {
            if (stats != NULL)
                stats->samples++;
            *s = (ecat_interp_t){.active = true, .from = v, .target = v, .out = v, .step = n_ramp};
            *out = v;
            return true;
        }
        s->zero_pending = false;
        if (v != s->target) {
            count_sample(s, n_ramp, stats);
            s->from = s->out;
            s->target = v;
            s->step = 0;
            s->since = 0;
            s->held_run = 0;
        }
        return advance(s, n_ramp, out);

    case ECAT_OUT_LOCK_BUSY:
    case ECAT_OUT_NONE:
    default:
        /* Not started, or the region was zeroed and must stay so until a valid sample comes. */
        if (!s->active || s->zero_pending)
            return false;
        return advance(s, n_ramp, out);
    }
}
