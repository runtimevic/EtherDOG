// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file dc_sync.h
 * @brief Keeping the bus cycle on the Distributed Clocks reference clock.
 *
 * The host clock that times the bus cycle drifts against the DC reference clock of the slaves
 * (some ppm). Left alone, the frame slides through the DC cycle and, sooner or later, misses the
 * window a DC-synchronous slave needs: it stays below OP, or faults in OP. ecat_dc_sync_step() is
 * the PI loop of SOEM's samples (ec_sync): from the DC time read with the last frame, the
 * correction to add to the next wake so the frame keeps a fixed phase of the DC cycle.
 */

#ifndef ECAT_DC_SYNC_H
#define ECAT_DC_SYNC_H

#include <stdint.h>

/** Where the frame is kept in the DC cycle: 50 us after its start, as SOEM's samples do */
#define ECAT_DC_SYNC_PHASE_NS 50000LL

/** The state of the loop: the integral of the error sign, and the last error (where the frame
 *  fell against its phase, in ns, folded to the nearest side of the cycle) */
typedef struct {
    int64_t integral;
    int64_t last_error_ns;
} ecat_dc_sync_t;

/** How close to its phase the frame has to be to count as settled before requesting OP */
#define ECAT_DC_SYNC_SETTLED_NS 10000LL

/** Start the loop again (a new bus start) */
void ecat_dc_sync_reset(ecat_dc_sync_t *sync);

/**
 * The correction, in ns, to add to the next wake (one cycle ahead) so the frame keeps @p phase_ns
 * into the DC cycle. Negative when the frame was late in the cycle, positive when early.
 *
 * @param sync        The loop state, updated
 * @param dc_time_ns  The DC system time read with the last frame (SOEM's DCtime); <= 0: none
 * @param cycle_ns    The bus cycle; <= 0: no correction
 * @param phase_ns    Where to keep the frame in the DC cycle
 * @return The correction in ns; 0 without a DC time or a valid cycle
 */
int64_t ecat_dc_sync_step(ecat_dc_sync_t *sync, int64_t dc_time_ns, int64_t cycle_ns, int64_t phase_ns);

#endif /* ECAT_DC_SYNC_H */
