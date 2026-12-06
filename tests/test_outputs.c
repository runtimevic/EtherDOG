// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file test_outputs.c
 * @brief outputs.c over a fake mapped master: resolving interpolated entries and routes against
 *        the layout, and applying them to the output region each cycle.
 */

#include "config.h"
#include "outputs.h"
#include "unity.h"

#include <stdlib.h>
#include <string.h>

static ecat_master_instance_t inst;
static edog_logger_t logger;
static uint8_t *out_region;
static uint8_t *in_region;

static ecat_pdo_t make_pdo(const char *index, const char *entry, uint8_t sub, uint8_t bits)
{
    ecat_pdo_t p;
    memset(&p, 0, sizeof(p));
    snprintf(p.index, sizeof(p.index), "%s", index);
    p.entries = (ecat_pdo_entry_t *)calloc(1, sizeof(ecat_pdo_entry_t));
    TEST_ASSERT_NOT_NULL(p.entries);
    p.entry_capacity = 1;
    p.entry_count = 1;
    snprintf(p.entries[0].index, sizeof(p.entries[0].index), "%s", entry);
    p.entries[0].subindex = sub;
    p.entries[0].bit_length = bits;
    return p;
}

static void layout_entry(int i, int pos, const char *pdo, const char *entry, uint8_t sub, bool output,
                         uint32_t bit, uint8_t bits)
{
    ecat_layout_entry_t *e = &inst.layout.entries[i];
    e->slave_position = pos;
    snprintf(e->pdo_index, sizeof(e->pdo_index), "%s", pdo);
    snprintf(e->entry_index, sizeof(e->entry_index), "%s", entry);
    e->entry_subindex = sub;
    e->is_output = output;
    e->bit_offset = bit;
    e->bit_length = bits;
}

/* Axis (1): RxPDO 0x1600 = 0x2C00:01 (16) at output byte 0, RxPDO 0x1623 = 0x607A (32) at
 * output byte 2. Supply (2): TxPDO 0x1A00 = 0x6000:01 (16) at input byte 0. The axis's 0x607A is
 * interpolated over 20 ms at 1 ms (21 cycles); the supply's 0x1A00 is copied to the axis's 0x1600. */
void setUp(void)
{
    memset(&inst, 0, sizeof(inst));
    edog_logger_init(&logger, "TEST");
    inst.config.master.cycle_time_us = 1000;
    inst.config.master.interp_sample_period_us = 20000;
    inst.config.master.interp_extra_cycles = 1;

    inst.config.slaves = (ecat_slave_t *)calloc(2, sizeof(ecat_slave_t));
    TEST_ASSERT_NOT_NULL(inst.config.slaves);
    inst.config.slave_capacity = inst.config.slave_count = 2;
    ecat_slave_t *ax = &inst.config.slaves[0];
    ax->position = 1;
    ax->rx_pdos = (ecat_pdo_t *)calloc(2, sizeof(ecat_pdo_t));
    TEST_ASSERT_NOT_NULL(ax->rx_pdos);
    ax->rx_pdo_capacity = ax->rx_pdo_count = 2;
    ax->rx_pdos[0] = make_pdo("0x1600", "0x2C00", 1, 16);
    ax->rx_pdos[1] = make_pdo("0x1623", "0x607A", 0, 32);
    ax->interpolate = (ecat_entry_ref_t *)calloc(1, sizeof(ecat_entry_ref_t));
    TEST_ASSERT_NOT_NULL(ax->interpolate);
    ax->interpolate[0].index = 0x607A;
    ax->interpolate_count = 1;
    ecat_slave_t *psu = &inst.config.slaves[1];
    psu->position = 2;
    psu->tx_pdos = (ecat_pdo_t *)calloc(1, sizeof(ecat_pdo_t));
    TEST_ASSERT_NOT_NULL(psu->tx_pdos);
    psu->tx_pdo_capacity = psu->tx_pdo_count = 1;
    psu->tx_pdos[0] = make_pdo("0x1A00", "0x6000", 1, 16);

    inst.config.master.routes = (ecat_route_t *)calloc(1, sizeof(ecat_route_t));
    TEST_ASSERT_NOT_NULL(inst.config.master.routes);
    inst.config.master.routes[0] = (ecat_route_t){2, 0x1A00, 1, 0x1600};
    inst.config.master.route_count = 1;

    TEST_ASSERT_EQUAL_INT(0, ecat_layout_init(&inst.layout, 3));
    layout_entry(0, 1, "0x1600", "0x2C00", 1, true, 0, 16);
    layout_entry(1, 1, "0x1623", "0x607A", 0, true, 16, 32);
    layout_entry(2, 2, "0x1A00", "0x6000", 1, false, 0, 16);
    inst.layout.entry_count = 3;
    inst.layout.output_bytes = 6;
    inst.layout.input_bytes = 2;

    inst.iomap = (uint8_t *)calloc(16, 1);
    TEST_ASSERT_NOT_NULL(inst.iomap);
    inst.iomap_capacity = 16;
    inst.soem_initialized = 1;
    out_region = inst.iomap;
    in_region = inst.iomap + 6;
    inst.ecx_context.grouplist[0].outputs = out_region;
    inst.ecx_context.grouplist[0].inputs = in_region;
}

void tearDown(void)
{
    ecat_outputs_free(&inst);
    ecat_master_instance_destroy(&inst);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* ---- resolve ---- */

void test_resolve_ShouldFindTheEntryAndTheRoute(void)
{
    TEST_ASSERT_EQUAL_INT(0, ecat_outputs_resolve(&inst, &logger));
    TEST_ASSERT_EQUAL_INT(1, inst.interp_rt_count);
    TEST_ASSERT_EQUAL_UINT32(2, inst.interp_rt[0].out_byte);
    TEST_ASSERT_EQUAL_UINT32(21, inst.interp_ramp_cycles);
    TEST_ASSERT_EQUAL_INT(1, inst.route_rt_count);
    TEST_ASSERT_EQUAL_UINT32(0, inst.route_rt[0].in_byte);
    TEST_ASSERT_EQUAL_UINT32(0, inst.route_rt[0].out_byte);
    TEST_ASSERT_EQUAL_UINT32(2, inst.route_rt[0].len);
}

void test_resolve_EntryNotInTheLayout_ShouldFailAndLeaveNothing(void)
{
    inst.layout.entry_count = 1; /* 0x607A and 0x1A00 not mapped */
    TEST_ASSERT_EQUAL_INT(-1, ecat_outputs_resolve(&inst, &logger));
    TEST_ASSERT_NULL(inst.interp_rt);
    TEST_ASSERT_NULL(inst.route_rt);
    TEST_ASSERT_EQUAL_INT(0, inst.interp_rt_count);
}

void test_resolve_EntryNotByteAligned_ShouldFail(void)
{
    inst.layout.entries[1].bit_offset = 17;
    TEST_ASSERT_EQUAL_INT(-1, ecat_outputs_resolve(&inst, &logger));
}

void test_resolve_EntryOutsideTheRegion_ShouldFail(void)
{
    inst.layout.output_bytes = 5;
    TEST_ASSERT_EQUAL_INT(-1, ecat_outputs_resolve(&inst, &logger));
}

void test_resolve_RoutePdoNotMapped_ShouldFail(void)
{
    inst.layout.entry_count = 2; /* the supply's TxPDO is not in the layout */
    TEST_ASSERT_EQUAL_INT(-1, ecat_outputs_resolve(&inst, &logger));
    TEST_ASSERT_NULL(inst.route_rt);
}

void test_resolve_NothingConfigured_ShouldSucceedWithEmptyTables(void)
{
    inst.config.slaves[0].interpolate_count = 0;
    inst.config.master.route_count = 0;
    TEST_ASSERT_EQUAL_INT(0, ecat_outputs_resolve(&inst, &logger));
    TEST_ASSERT_EQUAL_INT(0, inst.interp_rt_count);
    TEST_ASSERT_EQUAL_INT(0, inst.route_rt_count);
}

/* ---- apply ---- */

void test_apply_ShouldRampTheLittleEndianEntryInTheRegion(void)
{
    TEST_ASSERT_EQUAL_INT(0, ecat_outputs_resolve(&inst, &logger));
    ecat_outputs_reset(&inst);
    inst.last_exchange_ok = true;
    put32(out_region + 2, 1000u); /* the client's first frame */
    ecat_outputs_apply(&inst, ECAT_OUT_NEW_VALID);
    TEST_ASSERT_EQUAL_UINT32(1000u, get32(out_region + 2));
    put32(out_region + 2, 1000u + 2100u); /* the next sample */
    ecat_outputs_apply(&inst, ECAT_OUT_NEW_VALID);
    TEST_ASSERT_EQUAL_UINT32(1100u, get32(out_region + 2));
    ecat_outputs_apply(&inst, ECAT_OUT_NONE);
    TEST_ASSERT_EQUAL_UINT32(1200u, get32(out_region + 2));
    TEST_ASSERT_EQUAL_UINT64(2, atomic_load(&inst.interp_samples));
}

void test_apply_ShouldCopyTheRouteOverWhatTheClientWrote(void)
{
    TEST_ASSERT_EQUAL_INT(0, ecat_outputs_resolve(&inst, &logger));
    ecat_outputs_reset(&inst);
    in_region[0] = 0x34;
    in_region[1] = 0x12;
    out_region[0] = 0xEE; /* the client's bytes for 0x2C00 */
    out_region[1] = 0xEE;
    ecat_outputs_apply(&inst, ECAT_OUT_NEW_VALID);
    TEST_ASSERT_EQUAL_HEX8(0x34, out_region[0]);
    TEST_ASSERT_EQUAL_HEX8(0x12, out_region[1]);
    TEST_ASSERT_EQUAL_UINT64(1, atomic_load(&inst.route_copies));
}

void test_apply_Zeroed_ShouldKeepTheEntryAtZeroAndStillCopy(void)
{
    TEST_ASSERT_EQUAL_INT(0, ecat_outputs_resolve(&inst, &logger));
    ecat_outputs_reset(&inst);
    put32(out_region + 2, 5000u);
    ecat_outputs_apply(&inst, ECAT_OUT_NEW_VALID);
    memset(out_region, 0, 6); /* the data session zeroed the outputs */
    in_region[0] = 0x55;
    ecat_outputs_apply(&inst, ECAT_OUT_ZEROED);
    TEST_ASSERT_EQUAL_UINT32(0, get32(out_region + 2));
    TEST_ASSERT_EQUAL_HEX8(0x55, out_region[0]);
}

void test_reset_ShouldRestartEveryEntryAndTheCounters(void)
{
    TEST_ASSERT_EQUAL_INT(0, ecat_outputs_resolve(&inst, &logger));
    ecat_outputs_reset(&inst);
    put32(out_region + 2, 5000u);
    ecat_outputs_apply(&inst, ECAT_OUT_NEW_VALID);
    inst.last_exchange_ok = true;
    ecat_outputs_reset(&inst);
    TEST_ASSERT_FALSE(inst.interp_rt[0].st.active);
    TEST_ASSERT_FALSE(inst.last_exchange_ok);
    TEST_ASSERT_EQUAL_UINT64(0, atomic_load(&inst.interp_samples));
    TEST_ASSERT_EQUAL_UINT64(0, atomic_load(&inst.route_copies));
}

void test_free_ShouldLeaveEmptyTables(void)
{
    TEST_ASSERT_EQUAL_INT(0, ecat_outputs_resolve(&inst, &logger));
    ecat_outputs_free(&inst);
    TEST_ASSERT_NULL(inst.interp_rt);
    TEST_ASSERT_NULL(inst.route_rt);
    TEST_ASSERT_EQUAL_INT(0, inst.interp_rt_count);
    TEST_ASSERT_EQUAL_INT(0, inst.route_rt_count);
}
