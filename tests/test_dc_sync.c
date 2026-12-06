// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file test_dc_sync.c
 * @brief Unit tests for ecat_dc_sync_step(): the correction that keeps the bus cycle on the
 *        Distributed Clocks reference clock (the PI loop of SOEM's ec_sync samples).
 *
 * The host clock drifts against the DC reference clock (about -11 ppm measured on a test bench).
 * Without a correction, the frame slides through the DC cycle and, sooner or later, misses the
 * window a DC-synchronous drive needs (Beckhoff AX8000: fault 8180 after about a minute).
 */

#include "dc_sync.h"
#include "unity.h"

#include <stdint.h>

#define CYCLE_NS 1000000LL
#define PHASE_NS 50000LL

static ecat_dc_sync_t g_sync;

void setUp(void)
{
    ecat_dc_sync_reset(&g_sync);
}

void tearDown(void) {}

/* The frame on its phase: no correction. */
void test_on_phase_no_correction(void)
{
    TEST_ASSERT_EQUAL_INT64(0, ecat_dc_sync_step(&g_sync, 1000 * CYCLE_NS + PHASE_NS, CYCLE_NS, PHASE_NS));
}

/* Late in the DC cycle: wake earlier (a negative correction); early: later. */
void test_late_wakes_earlier_early_wakes_later(void)
{
    TEST_ASSERT_LESS_THAN_INT64(0, ecat_dc_sync_step(&g_sync, 1000 * CYCLE_NS + PHASE_NS + 20000, CYCLE_NS, PHASE_NS));
    ecat_dc_sync_reset(&g_sync);
    TEST_ASSERT_GREATER_THAN_INT64(0, ecat_dc_sync_step(&g_sync, 1000 * CYCLE_NS + PHASE_NS - 20000, CYCLE_NS, PHASE_NS));
}

/* A frame just before the phase, seen across the end of the DC cycle, is early, not 999 us late. */
void test_error_wraps_to_the_nearest_side(void)
{
    int64_t c = ecat_dc_sync_step(&g_sync, 1000 * CYCLE_NS + PHASE_NS - 10000 + CYCLE_NS, CYCLE_NS, PHASE_NS);
    TEST_ASSERT_GREATER_THAN_INT64(0, c);
    TEST_ASSERT_LESS_THAN_INT64(CYCLE_NS / 10, c);
}

/* Without a DC time or with a bad cycle, nothing to follow. */
void test_no_dc_time_or_bad_cycle_no_correction(void)
{
    TEST_ASSERT_EQUAL_INT64(0, ecat_dc_sync_step(&g_sync, 0, CYCLE_NS, PHASE_NS));
    TEST_ASSERT_EQUAL_INT64(0, ecat_dc_sync_step(&g_sync, 1000 * CYCLE_NS + 70000, 0, PHASE_NS));
    TEST_ASSERT_EQUAL_INT64(0, ecat_dc_sync_step(&g_sync, 1000 * CYCLE_NS + 70000, -5, PHASE_NS));
}

/* The goal: a host clock drifting -11 ppm against the DC clock. Each cycle reads the DC time at its
 * wake and sleeps one cycle plus the correction. After 5 s the frame is within 10 us of its phase and
 * stays there; without the correction it would have slid 55 us in those 5 s, 220 us in 20 s. */
static int64_t phase_error(int64_t dc)
{
    int64_t e = (dc - PHASE_NS) % CYCLE_NS;
    if (e > CYCLE_NS / 2)
        e -= CYCLE_NS;
    return e < 0 ? -e : e;
}

static int64_t run_drifting_host(int with_correction, int cycles, int64_t *max_err_after_5s)
{
    const double drift = -11e-6;
    double host = 0.0;
    const int64_t dc0 = 1000 * CYCLE_NS + 400000; /* starts 350 us off its phase */
    int64_t dc = dc0;
    *max_err_after_5s = 0;
    for (int k = 0; k < cycles; k++) {
        dc = dc0 + (int64_t)(host * (1.0 + drift));
        int64_t c = with_correction ? ecat_dc_sync_step(&g_sync, dc, CYCLE_NS, PHASE_NS) : 0;
        if (k >= 5000 && phase_error(dc) > *max_err_after_5s)
            *max_err_after_5s = phase_error(dc);
        host += (double)(CYCLE_NS + c);
    }
    return dc;
}

void test_follows_a_drifting_host_clock(void)
{
    int64_t max_err;
    run_drifting_host(1, 20000, &max_err);
    TEST_ASSERT_LESS_OR_EQUAL_INT64(10000, max_err);
}

void test_without_correction_the_frame_slides(void)
{
    int64_t max_err;
    run_drifting_host(0, 20000, &max_err);
    TEST_ASSERT_GREATER_THAN_INT64(100000, max_err);
}

/* A DC time that freezes (the same late value for a long time) cannot wind the loop up: the
 * correction stays within a quarter cycle, and a frame on its phase afterwards gets a small one. */
void test_frozen_dc_time_stays_bounded(void)
{
    int64_t c = 0;
    for (int k = 0; k < 100000; k++) {
        c = ecat_dc_sync_step(&g_sync, 1000 * CYCLE_NS + PHASE_NS + 300000, CYCLE_NS, PHASE_NS);
        TEST_ASSERT_GREATER_OR_EQUAL_INT64(-(CYCLE_NS / 4), c);
    }
    c = ecat_dc_sync_step(&g_sync, 1000 * CYCLE_NS + PHASE_NS, CYCLE_NS, PHASE_NS);
    TEST_ASSERT_LESS_OR_EQUAL_INT64(CYCLE_NS / 10 + 1, c < 0 ? -c : c);
}

/* The last error is where the frame fell against its phase, folded to the nearest side. */
void test_last_error_is_the_folded_phase_error(void)
{
    ecat_dc_sync_step(&g_sync, 1000 * CYCLE_NS + PHASE_NS + 20000, CYCLE_NS, PHASE_NS);
    TEST_ASSERT_EQUAL_INT64(20000, g_sync.last_error_ns);
    ecat_dc_sync_step(&g_sync, 1000 * CYCLE_NS + PHASE_NS - 10000 + CYCLE_NS, CYCLE_NS, PHASE_NS);
    TEST_ASSERT_EQUAL_INT64(-10000, g_sync.last_error_ns);
}

/* Settling: from 350 us off, a drifting host clock brings the frame within ECAT_DC_SYNC_SETTLED_NS
 * for 100 cycles in a row well inside the 2 s the OP request waits for it. */
void test_settles_within_two_seconds(void)
{
    const double drift = -11e-6;
    double host = 0.0;
    const int64_t dc0 = 1000 * CYCLE_NS + 400000;
    int in_a_row = 0, settled_at = -1;
    for (int k = 0; k < 2000 && settled_at < 0; k++) {
        int64_t dc = dc0 + (int64_t)(host * (1.0 + drift));
        int64_t c = ecat_dc_sync_step(&g_sync, dc, CYCLE_NS, PHASE_NS);
        int64_t e = g_sync.last_error_ns < 0 ? -g_sync.last_error_ns : g_sync.last_error_ns;
        in_a_row = e <= ECAT_DC_SYNC_SETTLED_NS ? in_a_row + 1 : 0;
        if (in_a_row >= 100)
            settled_at = k;
        host += (double)(CYCLE_NS + c);
    }
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, settled_at);
}
