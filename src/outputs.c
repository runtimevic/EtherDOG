// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

#include "outputs.h"

#include "layout.h"
#include "routes.h"

#include <stdlib.h>

static const ecat_slave_t *slave_at(const ecat_config_t *config, int position)
{
    for (int i = 0; i < config->slave_count; i++) {
        if (config->slaves[i].position == position)
            return &config->slaves[i];
    }
    return NULL;
}

/* Process data is little-endian on the wire whatever the host is. */
static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

void ecat_outputs_free(ecat_master_instance_t *inst)
{
    free(inst->interp_rt);
    inst->interp_rt = NULL;
    inst->interp_rt_count = 0;
    inst->interp_ramp_cycles = 0;
    free(inst->route_rt);
    inst->route_rt = NULL;
    inst->route_rt_count = 0;
}

static int resolve_interp(ecat_master_instance_t *inst, edog_logger_t *logger)
{
    const ecat_config_t *c = &inst->config;
    int total = 0;
    for (int i = 0; i < c->slave_count; i++)
        total += c->slaves[i].interpolate_count;
    if (total == 0)
        return 0;
    inst->interp_rt = (ecat_interp_rt_t *)calloc((size_t)total, sizeof(ecat_interp_rt_t));
    if (inst->interp_rt == NULL) {
        edog_log_error(logger, "Master '%s': out of memory for %d interpolated entries", inst->name,
                       total);
        return -1;
    }
    for (int i = 0; i < c->slave_count; i++) {
        const ecat_slave_t *s = &c->slaves[i];
        for (int k = 0; k < s->interpolate_count; k++) {
            const ecat_entry_ref_t *ref = &s->interpolate[k];
            const ecat_layout_entry_t *e =
                ecat_layout_find(&inst->layout, s->position, ref->index, ref->subindex, true);
            if (e == NULL || e->bit_length != 32 || e->bit_offset % 8u != 0 ||
                e->bit_offset / 8u + 4u > inst->layout.output_bytes) {
                edog_log_error(logger,
                               "Master '%s': interpolated entry 0x%04X:%u of slave %d is not a byte "
                               "aligned 32-bit output in the process image",
                               inst->name, ref->index, ref->subindex, s->position);
                return -1;
            }
            inst->interp_rt[inst->interp_rt_count++].out_byte = e->bit_offset / 8u;
        }
    }
    inst->interp_ramp_cycles = ecat_interp_ramp_cycles(
        c->master.interp_sample_period_us, (uint32_t)c->master.cycle_time_us,
        c->master.interp_extra_cycles);
    return 0;
}

static int resolve_routes(ecat_master_instance_t *inst, edog_logger_t *logger)
{
    const ecat_master_config_t *m = &inst->config.master;
    if (m->route_count == 0)
        return 0;
    inst->route_rt = (ecat_route_rt_t *)calloc((size_t)m->route_count, sizeof(ecat_route_rt_t));
    if (inst->route_rt == NULL) {
        edog_log_error(logger, "Master '%s': out of memory for %d routes", inst->name, m->route_count);
        return -1;
    }
    for (int i = 0; i < m->route_count; i++) {
        const ecat_route_t *r = &m->routes[i];
        const ecat_slave_t *from = slave_at(&inst->config, r->from_position);
        const ecat_slave_t *to = slave_at(&inst->config, r->to_position);
        uint32_t in_off = 0, in_len = 0, out_off = 0, out_len = 0;
        if (from == NULL || to == NULL ||
            ecat_pdo_range(from, &inst->layout, r->from_pdo, false, &in_off, &in_len) != 0 ||
            ecat_pdo_range(to, &inst->layout, r->to_pdo, true, &out_off, &out_len) != 0 ||
            in_len != out_len) {
            edog_log_error(logger,
                           "Master '%s': route from TxPDO 0x%04X of slave %d to RxPDO 0x%04X of "
                           "slave %d does not map to two byte aligned ranges of the same size",
                           inst->name, r->from_pdo, r->from_position, r->to_pdo, r->to_position);
            return -1;
        }
        inst->route_rt[inst->route_rt_count++] = (ecat_route_rt_t){in_off, out_off, in_len};
    }
    return 0;
}

int ecat_outputs_resolve(ecat_master_instance_t *inst, edog_logger_t *logger)
{
    ecat_outputs_free(inst);
    if (resolve_interp(inst, logger) != 0 || resolve_routes(inst, logger) != 0) {
        ecat_outputs_free(inst);
        return -1;
    }
    if (inst->interp_rt_count > 0 || inst->route_rt_count > 0)
        edog_log_info(logger, "Master '%s': %d interpolated entries (ramp %u cycles), %d routes",
                      inst->name, inst->interp_rt_count, (unsigned)inst->interp_ramp_cycles,
                      inst->route_rt_count);
    return 0;
}

void ecat_outputs_reset(ecat_master_instance_t *inst)
{
    for (int i = 0; i < inst->interp_rt_count; i++)
        inst->interp_rt[i].st = (ecat_interp_t){0};
    inst->last_exchange_ok = false;
    atomic_store(&inst->interp_samples, 0);
    atomic_store(&inst->interp_stall_cycles, 0);
    atomic_store(&inst->interp_interval_min, UINT32_MAX);
    atomic_store(&inst->interp_interval_max, 0);
    atomic_store(&inst->route_copies, 0);
}

void ecat_outputs_apply(ecat_master_instance_t *inst, ecat_out_event_t ev)
{
    uint8_t *out = ecat_layout_output_region(inst);
    const uint8_t *in = ecat_layout_input_region(inst);
    if (out == NULL)
        return;

    if (inst->interp_rt_count > 0) {
        ecat_interp_stats_t st = {.interval_min = UINT32_MAX};
        for (int i = 0; i < inst->interp_rt_count; i++) {
            ecat_interp_rt_t *e = &inst->interp_rt[i];
            uint32_t v = ev == ECAT_OUT_NEW_VALID ? get_le32(out + e->out_byte) : 0u;
            uint32_t w = 0;
            if (ecat_interp_step(&e->st, ev, v, inst->interp_ramp_cycles, inst->last_exchange_ok, &w,
                                 &st))
                put_le32(out + e->out_byte, w);
        }
        /* The bus thread is the only writer, so a load and a store make the min and max. */
        if (st.samples != 0)
            atomic_fetch_add_explicit(&inst->interp_samples, st.samples, memory_order_relaxed);
        if (st.stall_cycles != 0)
            atomic_fetch_add_explicit(&inst->interp_stall_cycles, st.stall_cycles,
                                      memory_order_relaxed);
        if (st.interval_min < atomic_load_explicit(&inst->interp_interval_min, memory_order_relaxed))
            atomic_store_explicit(&inst->interp_interval_min, st.interval_min, memory_order_relaxed);
        if (st.interval_max > atomic_load_explicit(&inst->interp_interval_max, memory_order_relaxed))
            atomic_store_explicit(&inst->interp_interval_max, st.interval_max, memory_order_relaxed);
    }

    if (inst->route_rt_count > 0 && in != NULL) {
        ecat_routes_copy(inst->route_rt, inst->route_rt_count, in, out);
        atomic_fetch_add_explicit(&inst->route_copies, 1, memory_order_relaxed);
    }
}
