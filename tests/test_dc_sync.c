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

#include <stdbool.h>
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

/* A DC time that freezes (no frame, or the reference clock not answering: SOEM keeps the last
 * DCtime) must not move the loop: it keeps the drift it learnt. The loop settled against a host
 * drifting -11 ppm, the DC time frozen for 2 s and for 60 s, then frames again: within 10 us of its
 * phase within 200 cycles. Integrating the frozen error instead left it 100 us off after 2 s
 * (across SYNC0) and took about a minute to come back after 60 s. */
static int64_t cycles_back_on_phase_after_freeze(int freeze_cycles)
{
    const double drift = -11e-6;
    double host = 0.0;
    const int64_t dc0 = 1000 * CYCLE_NS + PHASE_NS + 300000;
    int64_t frozen = 0;
    for (int k = 0; k < 20000 + freeze_cycles + 2000; k++) {
        int64_t dc = dc0 + (int64_t)(host * (1.0 + drift));
        bool freezing = k >= 20000 && k < 20000 + freeze_cycles;
        if (k == 20000)
            frozen = dc;
        int64_t c = ecat_dc_sync_step(&g_sync, freezing ? frozen : dc, CYCLE_NS, PHASE_NS);
        if (k >= 20000 + freeze_cycles) {
            int64_t e = phase_error(dc);
            if (e <= 10000)
                return k - (20000 + freeze_cycles);
        }
        host += (double)(CYCLE_NS + c);
    }
    return -1;
}

void test_frozen_dc_time_keeps_the_learnt_drift(void)
{
    int64_t n2 = cycles_back_on_phase_after_freeze(2000);
    TEST_ASSERT_GREATER_OR_EQUAL_INT64(0, n2);
    TEST_ASSERT_LESS_OR_EQUAL_INT64(200, n2);
    ecat_dc_sync_reset(&g_sync);
    int64_t n60 = cycles_back_on_phase_after_freeze(60000);
    TEST_ASSERT_GREATER_OR_EQUAL_INT64(0, n60);
    TEST_ASSERT_LESS_OR_EQUAL_INT64(200, n60);
}

/* A repeated DC time is not a sample: the loop says so, and moves nothing. */
void test_repeated_dc_time_is_not_a_sample(void)
{
    ecat_dc_sync_step(&g_sync, 1000 * CYCLE_NS + PHASE_NS + 20000, CYCLE_NS, PHASE_NS);
    TEST_ASSERT_TRUE(g_sync.fresh);
    int64_t integral = g_sync.integral;
    ecat_dc_sync_step(&g_sync, 1000 * CYCLE_NS + PHASE_NS + 20000, CYCLE_NS, PHASE_NS);
    TEST_ASSERT_FALSE(g_sync.fresh);
    TEST_ASSERT_EQUAL_INT64(integral, g_sync.integral);
    ecat_dc_sync_step(&g_sync, 0, CYCLE_NS, PHASE_NS);
    TEST_ASSERT_FALSE(g_sync.fresh);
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

/* --- Settling before OP: ecat_dc_settle_step(), counted in cycles --- */

static ecat_dc_settle_t g_settle;

/* Runs the loop from the worst phase (half a cycle off) with a host drifting -11 ppm until the
 * settling decides; returns the decision and the cycles it took. */
static ecat_dc_settle_state_t settle_from_worst(int64_t cycle_ns, int64_t *cycles_out)
{
    ecat_dc_sync_t sync;
    ecat_dc_sync_reset(&sync);
    ecat_dc_settle_reset(&g_settle);
    const double drift = -11e-6;
    double host = 0.0;
    const int64_t dc0 = 1000 * cycle_ns + PHASE_NS + cycle_ns / 2;
    ecat_dc_settle_state_t st = ECAT_DC_SETTLE_PENDING;
    int64_t k = 0;
    for (; k < 100000 && st == ECAT_DC_SETTLE_PENDING; k++) {
        int64_t dc = dc0 + (int64_t)(host * (1.0 + drift));
        int64_t c = ecat_dc_sync_step(&sync, dc, cycle_ns, PHASE_NS);
        st = ecat_dc_settle_step(&g_settle, sync.last_error_ns, sync.fresh, true, cycle_ns);
        host += (double)(cycle_ns + c);
    }
    *cycles_out = k;
    return st;
}

void test_settles_from_the_worst_phase_at_250us_1ms_4ms(void)
{
    const int64_t cycles[] = {250000, 1000000, 4000000};
    for (int i = 0; i < 3; i++) {
        int64_t n;
        TEST_ASSERT_EQUAL_INT(ECAT_DC_SETTLE_SETTLED, settle_from_worst(cycles[i], &n));
        TEST_ASSERT_LESS_THAN_INT64(ecat_dc_settle_max_cycles(cycles[i]), n);
    }
}

/* Without any DC-capable slave there is nothing to settle: settled on the first cycle. */
void test_no_dc_settles_at_once(void)
{
    ecat_dc_settle_reset(&g_settle);
    TEST_ASSERT_EQUAL_INT(ECAT_DC_SETTLE_SETTLED, ecat_dc_settle_step(&g_settle, 400000, false, false, CYCLE_NS));
}

/* An error that never comes within reach gives up at the cap, and stays given up. */
void test_gives_up_at_the_cap(void)
{
    ecat_dc_settle_reset(&g_settle);
    int64_t cap = ecat_dc_settle_max_cycles(CYCLE_NS);
    ecat_dc_settle_state_t st = ECAT_DC_SETTLE_PENDING;
    int64_t k = 0;
    for (; k < cap + 10 && st == ECAT_DC_SETTLE_PENDING; k++)
        st = ecat_dc_settle_step(&g_settle, 30000, true, true, CYCLE_NS);
    TEST_ASSERT_EQUAL_INT(ECAT_DC_SETTLE_GAVE_UP, st);
    TEST_ASSERT_EQUAL_INT64(cap, k);
    TEST_ASSERT_EQUAL_INT(ECAT_DC_SETTLE_GAVE_UP, ecat_dc_settle_step(&g_settle, 0, true, true, CYCLE_NS));
}

/* One bad cycle restarts the count of cycles in a row. */
void test_a_bad_cycle_restarts_the_count(void)
{
    ecat_dc_settle_reset(&g_settle);
    for (int k = 0; k < ECAT_DC_SETTLE_CYCLES - 1; k++)
        TEST_ASSERT_EQUAL_INT(ECAT_DC_SETTLE_PENDING, ecat_dc_settle_step(&g_settle, 5000, true, true, CYCLE_NS));
    TEST_ASSERT_EQUAL_INT(ECAT_DC_SETTLE_PENDING, ecat_dc_settle_step(&g_settle, 20000, true, true, CYCLE_NS));
    for (int k = 0; k < ECAT_DC_SETTLE_CYCLES - 1; k++)
        TEST_ASSERT_EQUAL_INT(ECAT_DC_SETTLE_PENDING, ecat_dc_settle_step(&g_settle, -5000, true, true, CYCLE_NS));
    TEST_ASSERT_EQUAL_INT(ECAT_DC_SETTLE_SETTLED, ecat_dc_settle_step(&g_settle, 0, true, true, CYCLE_NS));
}

/* The cap: the longer of 2 s and 1000 cycles. */
void test_cap_is_two_seconds_or_a_thousand_cycles(void)
{
    TEST_ASSERT_EQUAL_INT64(2000, ecat_dc_settle_max_cycles(1000000));
    TEST_ASSERT_EQUAL_INT64(8000, ecat_dc_settle_max_cycles(250000));
    TEST_ASSERT_EQUAL_INT64(1000, ecat_dc_settle_max_cycles(4000000));
}

/* Without fresh DC samples (DCtime 0 or the same, no frames) nothing counts as settled. */
void test_no_fresh_samples_stay_pending(void)
{
    ecat_dc_settle_reset(&g_settle);
    for (int k = 0; k < 200; k++)
        TEST_ASSERT_EQUAL_INT(ECAT_DC_SETTLE_PENDING, ecat_dc_settle_step(&g_settle, 0, false, true, CYCLE_NS));
}

/* 0x092C is sign and magnitude: bit 31 is the sign, not two's complement. */
void test_system_time_difference_is_sign_and_magnitude(void)
{
    TEST_ASSERT_EQUAL_INT64(0, ecat_dc_difference_ns(0x00000000u));
    TEST_ASSERT_EQUAL_INT64(25, ecat_dc_difference_ns(0x00000019u));
    TEST_ASSERT_EQUAL_INT64(-25, ecat_dc_difference_ns(0x80000019u));
    TEST_ASSERT_EQUAL_INT64(-2147483647LL, ecat_dc_difference_ns(0xFFFFFFFFu));
}

void test_the_largest_difference_keeps_its_sign_and_its_slave(void)
{
    ecat_dc_difference_max_t max = {0, 0, 0};
    ecat_dc_difference_add(&max, 1, 0x00000000u);
    TEST_ASSERT_EQUAL_INT(1, max.position);
    ecat_dc_difference_add(&max, 5, 0x80000190u);
    ecat_dc_difference_add(&max, 7, 0x00000064u);
    TEST_ASSERT_EQUAL_INT(3, max.slaves);
    TEST_ASSERT_EQUAL_INT(5, max.position);
    TEST_ASSERT_EQUAL_INT64(-400, max.difference_ns);
}

void test_the_difference_text_gives_no_figure_when_nothing_was_read(void)
{
    ecat_dc_difference_max_t max = {0, 0, 0};
    char text[96];
    ecat_dc_difference_text(&max, 4, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("not readable on any of 4 slaves", text);
    ecat_dc_difference_add(&max, 5, 0x80000190u);
    ecat_dc_difference_text(&max, 1, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("largest -400 ns, slave 5 (1 read, 1 not)", text);
}
