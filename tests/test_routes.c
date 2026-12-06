// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file test_routes.c
 * @brief Unit tests for routes.c: the slave-to-slave copy, and locating configured entries and
 *        whole PDOs (padding included) in the published layout.
 */

#include "routes.h"
#include "unity.h"

#include <string.h>

void setUp(void) {}
void tearDown(void) {}

/* Slave 5: RxPDO 0x1600 = 0x7000:01 (8) + pad (8) + 0x7000:02 (16);
 *          RxPDO 0x1601 = pad (8) + 0x7010:01 (24);
 *          TxPDO 0x1A00 = 0x6000:01 (16). */
static ecat_pdo_entry_t g_rx0[] = {
    {"0x7000", 1, 8, "a", ECAT_DTYPE_UINT8},
    {"0x0000", 0, 8, "", ECAT_DTYPE_PAD},
    {"0x7000", 2, 16, "b", ECAT_DTYPE_UINT16},
};
static ecat_pdo_entry_t g_rx1[] = {
    {"0x0000", 0, 8, "", ECAT_DTYPE_PAD},
    {"0x7010", 1, 24, "c", ECAT_DTYPE_UNKNOWN},
};
static ecat_pdo_entry_t g_tx0[] = {
    {"0x6000", 1, 16, "d", ECAT_DTYPE_UINT16},
};
static ecat_pdo_t g_rx_pdos[2];
static ecat_pdo_t g_tx_pdos[1];
static ecat_slave_t g_slave;

/* The layout SOEM would publish: outputs 0x1600 at bit 0, 0x1601 at bit 32; inputs 0x1A00 at
 * bit 64 of the input region. Padding entries are not listed. */
static ecat_layout_entry_t g_entries[] = {
    {5, "0x1600", "0x7000", 1, true, 0, 8, ECAT_DTYPE_UINT8, "a"},
    {5, "0x1600", "0x7000", 2, true, 16, 16, ECAT_DTYPE_UINT16, "b"},
    {5, "0x1601", "0x7010", 1, true, 40, 24, ECAT_DTYPE_UNKNOWN, "c"},
    {5, "0x1A00", "0x6000", 1, false, 64, 16, ECAT_DTYPE_UINT16, "d"},
    {7, "0x1600", "0x607a", 0, true, 96, 32, ECAT_DTYPE_INT32, "target"},
};
static ecat_layout_t g_layout;

static void build(void)
{
    memset(&g_slave, 0, sizeof(g_slave));
    g_slave.position = 5;
    memset(g_rx_pdos, 0, sizeof(g_rx_pdos));
    snprintf(g_rx_pdos[0].index, sizeof(g_rx_pdos[0].index), "0x1600");
    g_rx_pdos[0].entries = g_rx0;
    g_rx_pdos[0].entry_count = 3;
    snprintf(g_rx_pdos[1].index, sizeof(g_rx_pdos[1].index), "0x1601");
    g_rx_pdos[1].entries = g_rx1;
    g_rx_pdos[1].entry_count = 2;
    memset(g_tx_pdos, 0, sizeof(g_tx_pdos));
    snprintf(g_tx_pdos[0].index, sizeof(g_tx_pdos[0].index), "0x1A00");
    g_tx_pdos[0].entries = g_tx0;
    g_tx_pdos[0].entry_count = 1;
    g_slave.rx_pdos = g_rx_pdos;
    g_slave.rx_pdo_count = 2;
    g_slave.tx_pdos = g_tx_pdos;
    g_slave.tx_pdo_count = 1;

    memset(&g_layout, 0, sizeof(g_layout));
    g_layout.entries = g_entries;
    g_layout.entry_count = (int)(sizeof(g_entries) / sizeof(g_entries[0]));
    g_layout.output_bytes = 16;
    g_layout.input_bytes = 16;
}

/* ---- ecat_index_value ---- */

void test_index_value_ShouldParseAnyCaseAndBothPrefixes(void)
{
    TEST_ASSERT_EQUAL_INT64(0x607A, ecat_index_value("0x607A"));
    TEST_ASSERT_EQUAL_INT64(0x607A, ecat_index_value("0x607a"));
    TEST_ASSERT_EQUAL_INT64(0x607A, ecat_index_value("#x607A"));
}

void test_index_value_ShouldRejectMalformed(void)
{
    TEST_ASSERT_EQUAL_INT64(-1, ecat_index_value("607A"));
    TEST_ASSERT_EQUAL_INT64(-1, ecat_index_value("0x"));
    TEST_ASSERT_EQUAL_INT64(-1, ecat_index_value("0xZZ"));
    TEST_ASSERT_EQUAL_INT64(-1, ecat_index_value("0x123456789"));
    TEST_ASSERT_EQUAL_INT64(-1, ecat_index_value(NULL));
}

/* ---- PDOs ---- */

void test_pdo_bits_ShouldCountPadding(void)
{
    build();
    TEST_ASSERT_EQUAL_UINT32(32, ecat_pdo_bits(&g_rx_pdos[0]));
    TEST_ASSERT_EQUAL_UINT32(32, ecat_pdo_bits(&g_rx_pdos[1]));
    TEST_ASSERT_EQUAL_UINT32(16, ecat_pdo_bits(&g_tx_pdos[0]));
}

void test_find_pdo_ShouldLookInTheRightDirection(void)
{
    build();
    TEST_ASSERT_EQUAL_PTR(&g_rx_pdos[1], ecat_slave_find_pdo(&g_slave, 0x1601, true));
    TEST_ASSERT_EQUAL_PTR(&g_tx_pdos[0], ecat_slave_find_pdo(&g_slave, 0x1A00, false));
    TEST_ASSERT_NULL(ecat_slave_find_pdo(&g_slave, 0x1600, false));
    TEST_ASSERT_NULL(ecat_slave_find_pdo(&g_slave, 0x1A00, true));
}

void test_pdo_range_ShouldCoverTheWholePdo(void)
{
    build();
    uint32_t off = 99, len = 99;
    TEST_ASSERT_EQUAL_INT(0, ecat_pdo_range(&g_slave, &g_layout, 0x1600, true, &off, &len));
    TEST_ASSERT_EQUAL_UINT32(0, off);
    TEST_ASSERT_EQUAL_UINT32(4, len);
}

void test_pdo_range_LeadingPadding_ShouldStartBeforeTheFirstEntry(void)
{
    build();
    uint32_t off = 99, len = 99;
    TEST_ASSERT_EQUAL_INT(0, ecat_pdo_range(&g_slave, &g_layout, 0x1601, true, &off, &len));
    TEST_ASSERT_EQUAL_UINT32(4, off);
    TEST_ASSERT_EQUAL_UINT32(4, len);
}

void test_pdo_range_Inputs_ShouldUseTheInputRegion(void)
{
    build();
    uint32_t off = 99, len = 99;
    TEST_ASSERT_EQUAL_INT(0, ecat_pdo_range(&g_slave, &g_layout, 0x1A00, false, &off, &len));
    TEST_ASSERT_EQUAL_UINT32(8, off);
    TEST_ASSERT_EQUAL_UINT32(2, len);
}

/* A padding entry may be written with a non-zero index and data_type PAD: it is padding for the
 * layout, so it is padding here too. */
void test_pdo_range_PadTypedEntry_ShouldCountAsPadding(void)
{
    build();
    snprintf(g_rx1[0].index, sizeof(g_rx1[0].index), "0x0001");
    uint32_t off = 99, len = 99;
    TEST_ASSERT_EQUAL_INT(0, ecat_pdo_range(&g_slave, &g_layout, 0x1601, true, &off, &len));
    TEST_ASSERT_EQUAL_UINT32(4, off);
    snprintf(g_rx1[0].index, sizeof(g_rx1[0].index), "0x0000");
}

void test_pdo_range_NotByteAligned_ShouldFail(void)
{
    build();
    g_entries[3].bit_offset = 65;
    uint32_t off, len;
    TEST_ASSERT_EQUAL_INT(-1, ecat_pdo_range(&g_slave, &g_layout, 0x1A00, false, &off, &len));
    g_entries[3].bit_offset = 64;
}

void test_pdo_range_UnknownOrUnmapped_ShouldFail(void)
{
    build();
    uint32_t off, len;
    TEST_ASSERT_EQUAL_INT(-1, ecat_pdo_range(&g_slave, &g_layout, 0x1602, true, &off, &len));
    g_layout.entry_count = 2; /* 0x1601 configured but not in the layout */
    TEST_ASSERT_EQUAL_INT(-1, ecat_pdo_range(&g_slave, &g_layout, 0x1601, true, &off, &len));
}

/* ---- ecat_layout_find ---- */

void test_layout_find_ShouldCompareIndexesByValue(void)
{
    build();
    const ecat_layout_entry_t *e = ecat_layout_find(&g_layout, 7, 0x607A, 0, true);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL_UINT32(96, e->bit_offset);
}

void test_layout_find_ShouldMatchPositionSubindexAndDirection(void)
{
    build();
    TEST_ASSERT_NULL(ecat_layout_find(&g_layout, 5, 0x607A, 0, true));
    TEST_ASSERT_NULL(ecat_layout_find(&g_layout, 7, 0x607A, 1, true));
    TEST_ASSERT_NULL(ecat_layout_find(&g_layout, 7, 0x607A, 0, false));
}

/* ---- ecat_routes_copy ---- */

void test_copy_ShouldCopyEachRouteAndNothingElse(void)
{
    uint8_t in[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t out[8];
    memset(out, 0xEE, sizeof(out));
    const ecat_route_rt_t r[] = {{2, 4, 3}};
    ecat_routes_copy(r, 1, in, out);
    const uint8_t want[8] = {0xEE, 0xEE, 0xEE, 0xEE, 3, 4, 5, 0xEE};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(want, out, 8);
}

void test_copy_FanOut_ShouldCopyOneSourceToSeveralDestinations(void)
{
    uint8_t in[4] = {0xAB, 0xCD, 0, 0};
    uint8_t out[6];
    memset(out, 0, sizeof(out));
    const ecat_route_rt_t r[] = {{0, 0, 2}, {0, 4, 2}};
    ecat_routes_copy(r, 2, in, out);
    const uint8_t want[6] = {0xAB, 0xCD, 0, 0, 0xAB, 0xCD};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(want, out, 6);
}

void test_copy_ShouldOverwriteWhatTheClientWrote(void)
{
    uint8_t in[2] = {0x11, 0x22};
    uint8_t out[2] = {0x99, 0x99}; /* the client's frame was applied first */
    const ecat_route_rt_t r[] = {{0, 0, 2}};
    ecat_routes_copy(r, 1, in, out);
    TEST_ASSERT_EQUAL_HEX8(0x11, out[0]);
    TEST_ASSERT_EQUAL_HEX8(0x22, out[1]);
}

void test_copy_NoRoutes_ShouldTouchNothing(void)
{
    uint8_t in[2] = {1, 2}, out[2] = {9, 9};
    ecat_routes_copy(NULL, 0, in, out);
    TEST_ASSERT_EQUAL_HEX8(9, out[0]);
}

/* ---- #619: the PDO assignment the offsets depend on ---- */

void test_assign_matches_SameOrder_ShouldMatch(void)
{
    build();
    const uint16_t dev[] = {0x1600, 0x1601};
    TEST_ASSERT_TRUE(ecat_pdo_assign_matches(g_rx_pdos, 2, dev, 2));
}

void test_assign_matches_OtherOrderOfTheSameSize_ShouldNotMatch(void)
{
    build();
    const uint16_t dev[] = {0x1601, 0x1600}; /* both 32 bits: the layout cannot tell */
    TEST_ASSERT_FALSE(ecat_pdo_assign_matches(g_rx_pdos, 2, dev, 2));
}

void test_assign_matches_OtherCountOrPdo_ShouldNotMatch(void)
{
    build();
    const uint16_t one[] = {0x1600};
    TEST_ASSERT_FALSE(ecat_pdo_assign_matches(g_rx_pdos, 2, one, 1));
    const uint16_t other[] = {0x1600, 0x1602};
    TEST_ASSERT_FALSE(ecat_pdo_assign_matches(g_rx_pdos, 2, other, 2));
}

void test_assign_needs_check_ShouldCoverRouteEndsAndInterpolatedSlaves(void)
{
    build();
    ecat_slave_t slaves[2];
    memset(slaves, 0, sizeof(slaves));
    slaves[0] = g_slave;           /* position 5 */
    slaves[1].position = 7;
    ecat_entry_ref_t ref = {0x607A, 0};
    slaves[1].interpolate = &ref;
    slaves[1].interpolate_count = 1;
    ecat_route_t route = {5, 0x1A00, 9, 0x1600};
    ecat_config_t c;
    memset(&c, 0, sizeof(c));
    c.slaves = slaves;
    c.slave_count = 2;
    c.master.routes = &route;
    c.master.route_count = 1;
    TEST_ASSERT_TRUE(ecat_pdo_assign_needs_check(&c, &slaves[0], false));  /* route source: TxPDOs */
    TEST_ASSERT_FALSE(ecat_pdo_assign_needs_check(&c, &slaves[0], true));
    TEST_ASSERT_TRUE(ecat_pdo_assign_needs_check(&c, &slaves[1], true));   /* interpolated: RxPDOs */
    TEST_ASSERT_FALSE(ecat_pdo_assign_needs_check(&c, &slaves[1], false));
    route.to_position = 7;                                                  /* route destination */
    slaves[1].interpolate_count = 0;
    TEST_ASSERT_TRUE(ecat_pdo_assign_needs_check(&c, &slaves[1], true));
}
