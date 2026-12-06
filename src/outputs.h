// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file outputs.h
 * @brief Outputs the master writes itself, each bus cycle after the client's frame is applied
 *        and before the exchange: interpolated entries (interp.h) and slave-to-slave copies
 *        (routes.h). Whatever the client wrote there is overwritten.
 *
 * The tables are resolved against the layout at start (offsets, not pointers: the IOmap is
 * replaced on every start) and freed with it.
 */

#ifndef EDOG_OUTPUTS_H
#define EDOG_OUTPUTS_H

#include "config.h"
#include "interp.h"
#include "log.h"

/**
 * @brief Resolve the configured interpolated entries and routes against @p inst->layout.
 *
 * Fails, logging why, if an entry or PDO is not in the layout, is not byte aligned or does not
 * fit its region, or if a route's ends differ in size. The start then aborts like a layout error.
 *
 * @return 0, or -1 (nothing left allocated).
 */
int ecat_outputs_resolve(ecat_master_instance_t *inst, edog_logger_t *logger);

/** Free the resolved tables. Only when the bus thread is not running. */
void ecat_outputs_free(ecat_master_instance_t *inst);

/** Before the bus thread runs: every entry not started, no good exchange yet, counters zero. */
void ecat_outputs_reset(ecat_master_instance_t *inst);

/** Bus thread, after ecat_data_apply_outputs: write the interpolated entries, then the copies. */
void ecat_outputs_apply(ecat_master_instance_t *inst, ecat_out_event_t ev);

#endif /* EDOG_OUTPUTS_H */
