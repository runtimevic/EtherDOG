// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file interp.h
 * @brief Interpolation of 32-bit output entries between client samples (ethercat.interpolate).
 *
 * A client that writes a position setpoint (CiA 402 0x607A, cyclic synchronous position) once
 * per task period, slower than and not synchronised with the bus cycle, would hand the drive a
 * staircase. The bus thread instead moves each configured entry in a straight line from its
 * current output to the newest sample over n_ramp bus cycles, then holds it: it never
 * extrapolates, so the output always stays between the previous output and the newest sample.
 *
 * n_ramp is the client period in bus cycles plus a few extra ones: samples arrive one cycle
 * early or late because the client is not synchronised, and a ramp a little longer than the
 * period keeps the velocity constant instead of stopping for a cycle or jumping.
 *
 * Values are 32-bit two's complement and wrap (a multi-turn encoder counts 2^32 increments):
 * every difference is taken modulo 2^32 on unsigned integers, never with a signed overflow.
 */

#ifndef EDOG_INTERP_H
#define EDOG_INTERP_H

#include <stdbool.h>
#include <stdint.h>

/** What ecat_data_apply_outputs did to the output region this cycle. */
typedef enum {
    ECAT_OUT_NONE = 0,   /* no new frame: the region is as it was                     */
    ECAT_OUT_NEW_VALID,  /* the newest valid client frame was copied into the region  */
    ECAT_OUT_ZEROED,     /* the outputs are zero (no session, invalid frame, timeout) */
    ECAT_OUT_LOCK_BUSY,  /* the session lock was held: region kept; an interpolated entry
                          * keeps ramping as with ECAT_OUT_NONE (the lock does not guard it) */
} ecat_out_event_t;

/** State of one interpolated entry. Zero-initialised means "not started". */
typedef struct {
    bool     active;       /* false: the next valid sample passes through unramped */
    bool     zero_pending; /* zeros were applied; reset once an exchange carried them */
    uint32_t from;         /* output when the current ramp started                 */
    uint32_t target;       /* newest client sample                                 */
    uint32_t out;          /* output written to the region                         */
    uint32_t step;         /* cycles into the current ramp, 0..n_ramp              */
    uint32_t since;        /* cycles since the last sample (saturating)            */
    uint32_t held_run;     /* cycles held at the target since the ramp ended       */
} ecat_interp_t;

/**
 * Counters to measure the client's timing; ecat_interp_step only adds to them. Two samples belong
 * to the same movement when they arrive less than 2 * n_ramp cycles apart; a longer gap is a
 * standstill and counts for nothing. Initialise interval_min to UINT32_MAX.
 */
typedef struct {
    uint64_t samples;      /* new samples received                                         */
    uint64_t stall_cycles; /* cycles an entry stood still between two samples of a movement */
    uint32_t interval_min; /* fewest cycles between two samples of a movement              */
    uint32_t interval_max; /* most cycles between two samples of a movement                */
} ecat_interp_stats_t;

/** The int32_t with the same two's-complement bits as @p u, without implementation-defined casts. */
int32_t ecat_i32_from_u32(uint32_t u);

/**
 * @brief Ramp length in bus cycles: round(sample_period_us / cycle_us) (at least 1) plus
 *        @p extra_cycles. Returns 0 if @p cycle_us is 0.
 */
uint32_t ecat_interp_ramp_cycles(uint32_t sample_period_us, uint32_t cycle_us, uint32_t extra_cycles);

/**
 * @brief Advance one entry by one bus cycle.
 *
 * @param s            entry state
 * @param ev           what happened to the output region this cycle
 * @param v            the client's value for this entry; read only when @p ev is ECAT_OUT_NEW_VALID
 * @param n_ramp       ramp length in bus cycles (>= 1)
 * @param exchange_ok  whether the previous cycle's exchange had the expected working counter
 * @param out          set to the value to write when the function returns true
 * @param stats        counters to add to, or NULL
 * @return true if *out must be written to the entry in the output region
 */
bool ecat_interp_step(ecat_interp_t *s, ecat_out_event_t ev, uint32_t v, uint32_t n_ramp,
                      bool exchange_ok, uint32_t *out, ecat_interp_stats_t *stats);

#endif /* EDOG_INTERP_H */
