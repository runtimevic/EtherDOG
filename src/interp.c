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
static bool advance(ecat_interp_t *s, uint32_t n_ramp, uint32_t *out, ecat_interp_stats_t *stats)
{
    if (s->step < n_ramp) {
        s->step++;
        s->out = ramp_point(s, s->step, n_ramp);
    } else if (stats != NULL) {
        stats->held++;
    }
    *out = s->out;
    return true;
}

bool ecat_interp_step(ecat_interp_t *s, ecat_out_event_t ev, uint32_t v, uint32_t n_ramp,
                      bool exchange_ok, uint32_t *out, ecat_interp_stats_t *stats)
{
    if (n_ramp == 0)
        n_ramp = 1;

    switch (ev) {
    case ECAT_OUT_LOCK_BUSY:
        /* The region keeps the last output; neither advance nor reset. */
        return false;

    case ECAT_OUT_ZEROED:
        /* The region is zero. Only once a good exchange carried the zeros (controlword 0, the
         * drive disabled) may the next sample pass through unramped. */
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
        if (stats != NULL && (!s->active || v != s->target))
            stats->samples++;
        if (!s->active) {
            s->from = s->target = s->out = v;
            s->step = n_ramp;
            s->active = true;
            s->zero_pending = false;
            *out = v;
            return true;
        }
        s->zero_pending = false;
        if (v != s->target) {
            if (stats != NULL && s->step < n_ramp)
                stats->early++;
            s->from = s->out;
            s->target = v;
            s->step = 0;
        }
        return advance(s, n_ramp, out, stats);

    case ECAT_OUT_NONE:
    default:
        /* Not started, or the region was zeroed and must stay so until a valid sample comes. */
        if (!s->active || s->zero_pending)
            return false;
        return advance(s, n_ramp, out, stats);
    }
}
