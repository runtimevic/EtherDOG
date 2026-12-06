// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file routes.h
 * @brief Slave-to-slave copies on the bus thread (ethercat.routes), and where configured
 *        entries and PDOs sit in the process image.
 *
 * A route copies a whole TxPDO of one slave (inputs) into a whole RxPDO of another (outputs)
 * every bus cycle, without a round trip through the client: FSoE frames between a safety logic
 * and its terminals, or a power supply's status word to the axes it feeds. The copy takes the
 * input region of the previous exchange as it is, on every cycle: a frame that did not come back
 * leaves the old bytes, and copying them repeats the last data, which the receivers detect
 * (FSoE by its sequence, CRC and watchdog). All routes are copied in one call from one snapshot
 * of the inputs, so a route never mixes two exchanges.
 */

#ifndef EDOG_ROUTES_H
#define EDOG_ROUTES_H

#include "config.h"

#include <stdbool.h>
#include <stdint.h>

/** Copy every route from @p in (input region) to @p out (output region). */
void ecat_routes_copy(const ecat_route_rt_t *routes, int count, const uint8_t *in, uint8_t *out);

/** Numeric value of an index written "0x607A", "0x607a" or "#x607A"; -1 if malformed. */
int64_t ecat_index_value(const char *s);

/** Size of a configured PDO in bits, padding entries included. */
uint32_t ecat_pdo_bits(const ecat_pdo_t *pdo);

/**
 * @brief Find a configured PDO of @p slave by its index, in the RxPDOs (@p output) or TxPDOs.
 * @return the PDO, or NULL.
 */
const ecat_pdo_t *ecat_slave_find_pdo(const ecat_slave_t *slave, uint32_t pdo_index, bool output);

/**
 * @brief Where a whole PDO of @p slave sits in its region of @p layout, padding included.
 *
 * The layout lists only non-padding entries; the start is the first of them minus the padding
 * configured before it.
 *
 * @return 0 with *byte_off and *bytes set, or -1 (no such PDO, no entry of it in the layout, or
 *         not starting and ending on a byte boundary).
 */
int ecat_pdo_range(const ecat_slave_t *slave, const ecat_layout_t *layout, uint32_t pdo_index,
                   bool output, uint32_t *byte_off, uint32_t *bytes);

/**
 * @brief The layout entry of slave @p position, @p index:@p subindex, in the outputs (@p output)
 *        or the inputs. Indexes compare by value. @return the entry, or NULL.
 */
const ecat_layout_entry_t *ecat_layout_find(const ecat_layout_t *layout, int position,
                                            uint32_t index, uint8_t subindex, bool output);

/**
 * @brief Whether a slave's PDO assignment read from the device (0x1C12 or 0x1C13: @p n PDO
 *        indexes) is exactly the configured @p pdos, in the same order. The layout only checks
 *        the total size, and the offsets of interpolated entries and routes depend on the order.
 */
bool ecat_pdo_assign_matches(const ecat_pdo_t *pdos, int count, const uint16_t *assigned, int n);

/**
 * @brief Whether the order of @p slave's RxPDOs (@p rx) or TxPDOs matters for an interpolated
 *        entry or a route of @p config, so its assignment must be checked against the device.
 */
bool ecat_pdo_assign_needs_check(const ecat_config_t *config, const ecat_slave_t *slave, bool rx);

#endif /* EDOG_ROUTES_H */
