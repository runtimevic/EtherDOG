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

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Where the frame is kept in the DC cycle: 50 us after its start, as SOEM's samples do */
#define ECAT_DC_SYNC_PHASE_NS 50000LL

/** The state of the loop: the integral of the error sign, and the last error (where the frame
 *  fell against its phase, in ns, folded to the nearest side of the cycle) */
typedef struct {
    int64_t integral;
    int64_t last_error_ns;
    int64_t last_dc_time_ns; /* the DC time of the last sample, to tell a new one from a repeat */
    bool    fresh;           /* whether the last step had a new DC sample */
} ecat_dc_sync_t;

/** How close to its phase the frame has to be to count as settled before requesting OP */
#define ECAT_DC_SYNC_SETTLED_NS 10000LL
/** Settled after this many cycles in a row within ECAT_DC_SYNC_SETTLED_NS */
#define ECAT_DC_SETTLE_CYCLES 100
/** Give up settling after the longer of this time and ECAT_DC_SETTLE_MIN_CAP_CYCLES cycles (the
 *  loop converges in cycles: about 600 from half a cycle off at any cycle time) */
#define ECAT_DC_SETTLE_MAX_NS 2000000000LL
#define ECAT_DC_SETTLE_MIN_CAP_CYCLES 1000

/** Where the settling stands */
typedef enum {
    ECAT_DC_SETTLE_PENDING = 0,
    ECAT_DC_SETTLE_SETTLED,
    ECAT_DC_SETTLE_GAVE_UP
} ecat_dc_settle_state_t;

/** The settling count: cycles run, cycles in a row within reach, and the decision */
typedef struct {
    int64_t                cycles;
    int                    in_a_row;
    ecat_dc_settle_state_t state;
} ecat_dc_settle_t;

/** Start the count again */
void ecat_dc_settle_reset(ecat_dc_settle_t *settle);

/** The cap in cycles: the longer of ECAT_DC_SETTLE_MAX_NS and ECAT_DC_SETTLE_MIN_CAP_CYCLES */
int64_t ecat_dc_settle_max_cycles(int64_t cycle_ns);

/**
 * One cycle of the settling before OP. Without any DC-capable slave (@p has_dc false) there is
 * nothing to settle: SETTLED at once. Once decided, the decision stays.
 *
 * @param settle    The count, updated
 * @param error_ns  The loop's last error (ecat_dc_sync_t.last_error_ns)
 * @param fresh     Whether that error came from a new DC sample (ecat_dc_sync_t.fresh); a cycle
 *                  without one does not count towards settling
 * @param has_dc    Whether the group has a DC-capable slave
 * @param cycle_ns  The bus cycle
 * @return PENDING, SETTLED or GAVE_UP
 */
ecat_dc_settle_state_t ecat_dc_settle_step(ecat_dc_settle_t *settle, int64_t error_ns, bool fresh,
                                           bool has_dc, int64_t cycle_ns);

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

/** The largest System Time Difference (0x092C) read so far, and whose it is */
typedef struct {
    int     slaves;        /* how many were added */
    int     position;      /* 0 while none was */
    int64_t difference_ns; /* with its sign: positive when the slave's copy runs ahead */
} ecat_dc_difference_max_t;

/** Register 0x092C in ns: bits 0..30 are the magnitude and bit 31 the sign (set: the slave's copy
 *  of the system time is behind the one received) */
int64_t ecat_dc_difference_ns(uint32_t reg);

/** Take the 0x092C of the slave at @p position into @p max */
void ecat_dc_difference_add(ecat_dc_difference_max_t *max, int position, uint32_t reg);

/** The log text of @p max into @p buf; @p unread, how many slaves could not be read. Without any
 *  read it gives no figure: 0 ns would pass for clocks in step */
void ecat_dc_difference_text(const ecat_dc_difference_max_t *max, int unread, char *buf, size_t size);

#endif /* ECAT_DC_SYNC_H */
