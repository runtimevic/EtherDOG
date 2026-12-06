// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file test_interp.c
 * @brief Unit tests for interp.c: the event table of one interpolated entry, the ramp length,
 *        the wrap-around arithmetic and a seeded property over random event sequences.
 */

#include "interp.h"
#include "unity.h"

#include <stdint.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

/* One bus cycle; returns the output the region holds afterwards (last written value). */
static uint32_t g_region;

static void cycle(ecat_interp_t *s, ecat_out_event_t ev, uint32_t v, uint32_t n, bool ok,
                  ecat_interp_stats_t *st)
{
    if (ev == ECAT_OUT_NEW_VALID)
        g_region = v; /* the client frame is copied first */
    else if (ev == ECAT_OUT_ZEROED)
        g_region = 0;
    uint32_t out = 0;
    if (ecat_interp_step(s, ev, v, n, ok, &out, st))
        g_region = out;
}

/* An active entry resting at @p at. */
static ecat_interp_t active_at(uint32_t at)
{
    ecat_interp_t s;
    memset(&s, 0, sizeof(s));
    cycle(&s, ECAT_OUT_NEW_VALID, at, 21, true, NULL);
    return s;
}

/* ---- ecat_i32_from_u32 ---- */

void test_i32_from_u32_ShouldKeepTheTwosComplementBits(void)
{
    TEST_ASSERT_EQUAL_INT32(0, ecat_i32_from_u32(0u));
    TEST_ASSERT_EQUAL_INT32(INT32_MAX, ecat_i32_from_u32(0x7FFFFFFFu));
    TEST_ASSERT_EQUAL_INT32(INT32_MIN, ecat_i32_from_u32(0x80000000u));
    TEST_ASSERT_EQUAL_INT32(-1, ecat_i32_from_u32(0xFFFFFFFFu));
    TEST_ASSERT_EQUAL_INT32(-100, ecat_i32_from_u32((uint32_t)0 - 100u));
}

/* ---- ecat_interp_ramp_cycles ---- */

void test_ramp_cycles_ShouldBeThePeriodInCyclesPlusTheExtra(void)
{
    TEST_ASSERT_EQUAL_UINT32(21, ecat_interp_ramp_cycles(20000, 1000, 1));
    TEST_ASSERT_EQUAL_UINT32(11, ecat_interp_ramp_cycles(20000, 2000, 1));
    TEST_ASSERT_EQUAL_UINT32(22, ecat_interp_ramp_cycles(20000, 1000, 2));
}

void test_ramp_cycles_ShouldRoundToTheNearestCycle(void)
{
    TEST_ASSERT_EQUAL_UINT32(8, ecat_interp_ramp_cycles(20000, 3000, 1)); /* 6.67 -> 7 */
    TEST_ASSERT_EQUAL_UINT32(7, ecat_interp_ramp_cycles(19000, 3000, 1)); /* 6.33 -> 6 */
}

void test_ramp_cycles_ShouldBeAtLeastOneCyclePlusTheExtra(void)
{
    TEST_ASSERT_EQUAL_UINT32(2, ecat_interp_ramp_cycles(100, 1000, 1));
    TEST_ASSERT_EQUAL_UINT32(1, ecat_interp_ramp_cycles(100, 1000, 0));
}

void test_ramp_cycles_ShouldBeZeroWithoutACycle(void)
{
    TEST_ASSERT_EQUAL_UINT32(0, ecat_interp_ramp_cycles(20000, 0, 1));
}

/* ---- the first sample ---- */

void test_step_FirstValidSample_ShouldPassThroughUnramped(void)
{
    ecat_interp_t s;
    memset(&s, 0, sizeof(s));
    g_region = 0;
    cycle(&s, ECAT_OUT_NEW_VALID, 123456u, 21, true, NULL);
    TEST_ASSERT_EQUAL_UINT32(123456u, g_region);
    TEST_ASSERT_TRUE(s.active);
}

void test_step_NoneWhileNotStarted_ShouldNotWrite(void)
{
    ecat_interp_t s;
    memset(&s, 0, sizeof(s));
    uint32_t out = 77;
    TEST_ASSERT_FALSE(ecat_interp_step(&s, ECAT_OUT_NONE, 0, 21, true, &out, NULL));
    TEST_ASSERT_FALSE(s.active);
}

/* ---- the ramp ---- */

void test_step_NewSample_ShouldRampLinearlyAndEndExactly(void)
{
    ecat_interp_t s = active_at(0);
    cycle(&s, ECAT_OUT_NEW_VALID, 2100u, 21, true, NULL);
    TEST_ASSERT_EQUAL_UINT32(100u, g_region);
    for (uint32_t k = 2; k <= 21; k++) {
        cycle(&s, ECAT_OUT_NONE, 0, 21, true, NULL);
        TEST_ASSERT_EQUAL_UINT32(100u * k, g_region);
    }
}

void test_step_AfterTheRamp_ShouldHoldTheSampleWithoutExtrapolating(void)
{
    ecat_interp_t s = active_at(0);
    cycle(&s, ECAT_OUT_NEW_VALID, 2100u, 21, true, NULL);
    for (int k = 0; k < 40; k++)
        cycle(&s, ECAT_OUT_NONE, 0, 21, true, NULL);
    TEST_ASSERT_EQUAL_UINT32(2100u, g_region);
}

void test_step_RepeatedSample_ShouldKeepTheRampGoing(void)
{
    ecat_interp_t s = active_at(0);
    cycle(&s, ECAT_OUT_NEW_VALID, 2100u, 21, true, NULL);
    cycle(&s, ECAT_OUT_NEW_VALID, 2100u, 21, true, NULL); /* the client repeats it every cycle */
    cycle(&s, ECAT_OUT_NEW_VALID, 2100u, 21, true, NULL);
    TEST_ASSERT_EQUAL_UINT32(300u, g_region);
}

void test_step_ReversalMidRamp_ShouldStartFromTheCurrentOutput(void)
{
    ecat_interp_t s = active_at(0);
    cycle(&s, ECAT_OUT_NEW_VALID, 2100u, 21, true, NULL);
    for (int k = 0; k < 9; k++)
        cycle(&s, ECAT_OUT_NONE, 0, 21, true, NULL);
    TEST_ASSERT_EQUAL_UINT32(1000u, g_region);
    cycle(&s, ECAT_OUT_NEW_VALID, (uint32_t)0 - 1100u, 21, true, NULL); /* -1100: back */
    TEST_ASSERT_EQUAL_INT32(900, ecat_i32_from_u32(g_region));           /* 1000 - 2100/21 */
}

/* At a constant speed of 100 per cycle, samples every 19, 20 or 21 cycles (the client is not
 * synchronised): the output must move on every cycle, never stop and never jump. */
void test_step_JitteredSamples_ShouldNeverStallNorJump(void)
{
    const uint32_t n = ecat_interp_ramp_cycles(20000, 1000, 1);
    ecat_interp_stats_t st;
    memset(&st, 0, sizeof(st));
    st.interval_min = UINT32_MAX;
    ecat_interp_t s = active_at(0);
    const int gaps[] = {20, 19, 21, 20, 21, 19, 20, 20, 21, 19, 21, 20};
    uint32_t t = 0, prev = 0;
    for (size_t g = 0; g < sizeof(gaps) / sizeof(gaps[0]); g++) {
        for (int k = 0; k < gaps[g]; k++) {
            ecat_interp_stats_t *count = g == 0 ? NULL : &st; /* from the second sample on */
            if (k == 0)
                cycle(&s, ECAT_OUT_NEW_VALID, 100u * (t + 20), n, true, count);
            else
                cycle(&s, ECAT_OUT_NONE, 0, n, true, count);
            int32_t d = ecat_i32_from_u32(g_region - prev);
            if (g > 0) {
                TEST_ASSERT_TRUE_MESSAGE(d > 0, "the output stopped for a cycle");
                TEST_ASSERT_TRUE_MESSAGE(d < 200, "the output jumped");
            }
            prev = g_region;
            t++;
        }
    }
    TEST_ASSERT_EQUAL_UINT64(0, st.stall_cycles);
    TEST_ASSERT_EQUAL_UINT64(sizeof(gaps) / sizeof(gaps[0]) - 1, st.samples);
    TEST_ASSERT_EQUAL_UINT32(19, st.interval_min);
    TEST_ASSERT_EQUAL_UINT32(21, st.interval_max);
}

static ecat_interp_stats_t fresh_stats(void)
{
    ecat_interp_stats_t st;
    memset(&st, 0, sizeof(st));
    st.interval_min = UINT32_MAX;
    return st;
}

/* A sample 23 cycles after the last one, with a ramp of 21: the entry stood still 2 cycles in the
 * middle of a movement. */
void test_step_LateSample_ShouldHoldAndCountTheStallOfTheMovement(void)
{
    ecat_interp_stats_t st = fresh_stats();
    ecat_interp_t s = active_at(0);
    cycle(&s, ECAT_OUT_NEW_VALID, 2100u, 21, true, &st);
    for (int k = 0; k < 22; k++)
        cycle(&s, ECAT_OUT_NONE, 0, 21, true, &st);
    TEST_ASSERT_EQUAL_UINT32(2100u, g_region);
    TEST_ASSERT_EQUAL_UINT64(0, st.stall_cycles); /* not yet: no next sample to tell */
    cycle(&s, ECAT_OUT_NEW_VALID, 4200u, 21, true, &st);
    TEST_ASSERT_EQUAL_UINT64(2, st.stall_cycles);
    TEST_ASSERT_EQUAL_UINT32(23, st.interval_max);
}

/* An entry at rest for a long time, then a new movement: neither a stall nor an interval. */
void test_step_StandstillThenNewMovement_ShouldNotCountAStall(void)
{
    ecat_interp_stats_t st = fresh_stats();
    ecat_interp_t s = active_at(0);
    cycle(&s, ECAT_OUT_NEW_VALID, 2100u, 21, true, NULL);
    for (int k = 0; k < 500; k++)
        cycle(&s, ECAT_OUT_NEW_VALID, 2100u, 21, true, &st); /* the client repeats it */
    cycle(&s, ECAT_OUT_NEW_VALID, 4200u, 21, true, &st);
    TEST_ASSERT_EQUAL_UINT64(1, st.samples);
    TEST_ASSERT_EQUAL_UINT64(0, st.stall_cycles);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, st.interval_min);
    TEST_ASSERT_EQUAL_UINT32(0, st.interval_max);
}

void test_step_EarlySample_ShouldRecordItsInterval(void)
{
    ecat_interp_stats_t st = fresh_stats();
    ecat_interp_t s = active_at(0);
    cycle(&s, ECAT_OUT_NEW_VALID, 2100u, 21, true, &st);
    cycle(&s, ECAT_OUT_NEW_VALID, 4200u, 21, true, &st);
    TEST_ASSERT_EQUAL_UINT64(2, st.samples);
    TEST_ASSERT_EQUAL_UINT32(1, st.interval_min);
}

/* ---- wrap-around ---- */

void test_step_CrossingTwoToThe31_ShouldMoveTheShortWay(void)
{
    const uint32_t start = 0x7FFFFF00u, end = 0x80000100u; /* +512 across INT32_MAX */
    ecat_interp_t s = active_at(start);
    cycle(&s, ECAT_OUT_NEW_VALID, end, 16, true, NULL);
    uint32_t prev = start;
    for (int k = 1; k < 16; k++) {
        int32_t d = ecat_i32_from_u32(g_region - prev);
        TEST_ASSERT_EQUAL_INT32(32, d);
        prev = g_region;
        cycle(&s, ECAT_OUT_NONE, 0, 16, true, NULL);
    }
    TEST_ASSERT_EQUAL_HEX32(end, g_region);
}

void test_step_CrossingZeroBackwards_ShouldMoveTheShortWay(void)
{
    ecat_interp_t s = active_at(100u);
    cycle(&s, ECAT_OUT_NEW_VALID, (uint32_t)0 - 100u, 4, true, NULL); /* 100 -> -100 */
    TEST_ASSERT_EQUAL_INT32(50, ecat_i32_from_u32(g_region));
    cycle(&s, ECAT_OUT_NONE, 0, 4, true, NULL);
    TEST_ASSERT_EQUAL_INT32(0, ecat_i32_from_u32(g_region));
    cycle(&s, ECAT_OUT_NONE, 0, 4, true, NULL);
    cycle(&s, ECAT_OUT_NONE, 0, 4, true, NULL);
    TEST_ASSERT_EQUAL_INT32(-100, ecat_i32_from_u32(g_region));
}

/* ---- zeroed outputs ---- */

void test_step_ZeroesThatReachedTheDrive_ShouldRestartUnramped(void)
{
    ecat_interp_t s = active_at(5000u);
    cycle(&s, ECAT_OUT_ZEROED, 0, 21, true, NULL);  /* the exchange before carried 5000 */
    TEST_ASSERT_EQUAL_UINT32(0, g_region);
    TEST_ASSERT_TRUE(s.active);
    cycle(&s, ECAT_OUT_ZEROED, 0, 21, true, NULL);  /* the zeros went out in a good exchange */
    TEST_ASSERT_FALSE(s.active);
    cycle(&s, ECAT_OUT_NEW_VALID, 9000u, 21, true, NULL);
    TEST_ASSERT_EQUAL_UINT32(9000u, g_region);
}

void test_step_ZeroesThatWereLost_ShouldRampFromTheLastOutput(void)
{
    ecat_interp_t s = active_at(5000u);
    cycle(&s, ECAT_OUT_ZEROED, 0, 21, true, NULL);
    cycle(&s, ECAT_OUT_ZEROED, 0, 21, false, NULL); /* the exchange that carried them failed */
    TEST_ASSERT_TRUE(s.active);
    cycle(&s, ECAT_OUT_NEW_VALID, 5000u + 2100u, 21, true, NULL);
    TEST_ASSERT_EQUAL_UINT32(5100u, g_region);
}

/* One zero cycle that reached the drive, then a valid sample: the code ramps (conservative: two
 * zero cycles are needed, the first one delivered, before a sample passes through unramped). */
void test_step_OneZeroCycleThenValid_ShouldRampFromTheLastOutput(void)
{
    ecat_interp_t s = active_at(5000u);
    cycle(&s, ECAT_OUT_ZEROED, 0, 21, true, NULL);
    cycle(&s, ECAT_OUT_NEW_VALID, 5000u + 2100u, 21, true, NULL);
    TEST_ASSERT_TRUE(s.active);
    TEST_ASSERT_EQUAL_UINT32(5100u, g_region);
}

void test_step_ZeroedWhileNotStarted_ShouldNotWrite(void)
{
    ecat_interp_t s;
    memset(&s, 0, sizeof(s));
    uint32_t out = 77;
    TEST_ASSERT_FALSE(ecat_interp_step(&s, ECAT_OUT_ZEROED, 0, 21, true, &out, NULL));
    TEST_ASSERT_FALSE(s.active);
}

void test_step_SessionReopenedWithoutZeroes_ShouldRamp(void)
{
    ecat_interp_t s = active_at(5000u);
    /* a new session: the client's first frame comes in without any zeroed cycle in between */
    cycle(&s, ECAT_OUT_NEW_VALID, 5000u + 2100u, 21, true, NULL);
    TEST_ASSERT_EQUAL_UINT32(5100u, g_region);
}

/* ---- lock busy ---- */

/* The session lock does not guard the interpolation state: a busy lock keeps the ramp going like a
 * cycle without a new frame, instead of stopping the axis for a cycle. */
void test_step_LockBusy_ShouldKeepTheRampGoing(void)
{
    ecat_interp_t s = active_at(0);
    cycle(&s, ECAT_OUT_NEW_VALID, 2100u, 21, true, NULL);
    cycle(&s, ECAT_OUT_LOCK_BUSY, 0, 21, true, NULL);
    TEST_ASSERT_EQUAL_UINT32(200u, g_region);
    TEST_ASSERT_TRUE(s.active);
    cycle(&s, ECAT_OUT_NONE, 0, 21, true, NULL);
    TEST_ASSERT_EQUAL_UINT32(300u, g_region);
}

void test_step_LockBusyThenZeroed_ShouldResetOnceTheZeroesWentOut(void)
{
    ecat_interp_t s = active_at(3000u);
    cycle(&s, ECAT_OUT_LOCK_BUSY, 0, 21, true, NULL);
    cycle(&s, ECAT_OUT_ZEROED, 0, 21, true, NULL);
    cycle(&s, ECAT_OUT_ZEROED, 0, 21, true, NULL);
    TEST_ASSERT_FALSE(s.active);
}

/* ---- property, seed 314 ----
 * Random events and samples; whenever the entry writes, its output lies on the short arc between
 * the ramp start and the target, and a constant input is reached within n_ramp cycles. */

static uint32_t g_lcg = 314u;

static uint32_t lcg(void)
{
    g_lcg = g_lcg * 1664525u + 1013904223u;
    return g_lcg;
}

void test_step_Property_OutputStaysBetweenStartAndTarget(void)
{
    for (int c = 0; c < 200; c++) {
        ecat_interp_t s;
        memset(&s, 0, sizeof(s));
        uint32_t n = 1 + lcg() % 30;
        uint32_t sample = lcg();
        for (int k = 0; k < 400; k++) {
            uint32_t r = lcg() % 100;
            ecat_out_event_t ev = r < 40 ? ECAT_OUT_NEW_VALID
                                : r < 90 ? ECAT_OUT_NONE
                                : r < 96 ? ECAT_OUT_ZEROED
                                         : ECAT_OUT_LOCK_BUSY;
            if (ev == ECAT_OUT_NEW_VALID && lcg() % 4 == 0)
                sample += (uint32_t)(int32_t)(ecat_i32_from_u32(lcg()) / 1024);
            uint32_t out = 0;
            bool wrote = ecat_interp_step(&s, ev, sample, n, lcg() % 8 != 0, &out, NULL);
            if (wrote) {
                int32_t span = ecat_i32_from_u32(s.target - s.from);
                int32_t done = ecat_i32_from_u32(out - s.from);
                if (span >= 0)
                    TEST_ASSERT_TRUE(done >= 0 && done <= span);
                else
                    TEST_ASSERT_TRUE(done <= 0 && done >= span);
            }
        }
        /* settle: a constant valid input is reached within n cycles */
        for (uint32_t k = 0; k < n; k++) {
            uint32_t out = 0;
            (void)ecat_interp_step(&s, ECAT_OUT_NEW_VALID, sample, n, true, &out, NULL);
        }
        TEST_ASSERT_EQUAL_HEX32(sample, s.out);
    }
}
