// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file sdo_read.h
 * @brief The "sdo-read" control command without the bus: its parameters, the error SOEM
 *        reported for the read, and its JSON reply.
 *
 * The read itself (ecat_master_sdo_read, master.h) runs on the control thread under the
 * acyclic lock, like diagnostics-slave, never on the bus thread: the bus thread does not take
 * that lock and keeps exchanging process data. While a read holds the lock, slave recovery and
 * the monitor's mailbox pass (CoE emergencies) wait for it, so each read is bounded:
 * - one at a time (the lock), waiting at most its own timeout for it ("busy, retry");
 * - a short timeout, 100 ms by default and ECAT_SDO_READ_MAX_TIMEOUT_MS at most, for the wait
 *   and the read together, never SOEM's whole EC_TIMEOUTRXM (700 ms);
 * - at most ECAT_SDO_READ_MAX_BYTES, and never more than one mailbox frame (see
 *   ecat_sdo_read_limit), so SOEM never runs its segmented upload;
 * - at most ECAT_SDO_READ_RATE_PER_S reads per second per master; the rest are refused.
 */

#ifndef EDOG_SDO_READ_H
#define EDOG_SDO_READ_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cjson/cJSON.h"
#include "soem/soem.h"

/** Largest object one sdo-read returns, and the default max_size. */
#define ECAT_SDO_READ_MAX_BYTES 256

/** Default and longest timeout of one sdo-read, the wait for the acyclic lock included. */
#define ECAT_SDO_READ_DEFAULT_TIMEOUT_MS 100
#define ECAT_SDO_READ_MAX_TIMEOUT_MS 500

/** Most sdo-reads one master takes in any second. */
#define ECAT_SDO_READ_RATE_PER_S 20

/** One SDO upload request, validated. */
typedef struct {
    uint16_t index;
    uint8_t subindex;
    bool complete_access; /**< subindex 0 or 1 only */
    int max_size;         /**< 1..ECAT_SDO_READ_MAX_BYTES */
    int timeout_ms;       /**< 1..ECAT_SDO_READ_MAX_TIMEOUT_MS */
} ecat_sdo_read_req_t;

/** The times of the last reads a master took (control thread only). Zeroed to start. */
typedef struct {
    uint64_t at_ms[ECAT_SDO_READ_RATE_PER_S]; /**< ring; at_ms[next] is the oldest when full */
    int count;
    int next;
} ecat_sdo_read_rate_t;

/** What came back from one ecx_SDOread. */
typedef struct {
    int wkc;           /**< SOEM's working counter; > 0 means the object was read */
    int limit;         /**< the largest object the read accepted (ecat_sdo_read_limit) */
    int size;          /**< bytes read, valid when wkc > 0 */
    bool has_error;    /**< SOEM reported an error for this slave and index */
    ec_errort error;   /**< that error (an SDO abort or a packet error), when has_error */
} ecat_sdo_read_result_t;

/**
 * @brief Validate the SDO part of the params of "sdo-read" (master and slave are checked by
 *        the caller): "index" an integer in 0..0xFFFF, "subindex" an integer in 0..255 (0 or 1
 *        with "complete_access"), "complete_access" a boolean (default false), "max_size"
 *        an integer in 1..ECAT_SDO_READ_MAX_BYTES (default ECAT_SDO_READ_MAX_BYTES) and
 *        "timeout_ms" an integer in 1..ECAT_SDO_READ_MAX_TIMEOUT_MS (default
 *        ECAT_SDO_READ_DEFAULT_TIMEOUT_MS).
 *
 * @return 0 with @p req filled, or -1 with the reason in @p err.
 */
int ecat_sdo_read_parse(const cJSON *params, ecat_sdo_read_req_t *req, char *err,
                        size_t err_size);

/**
 * @brief Take one read at @p now_ms (a monotonic clock) if fewer than
 *        ECAT_SDO_READ_RATE_PER_S were taken in the second before; a refused one is not
 *        counted.
 */
bool ecat_sdo_read_rate_take(ecat_sdo_read_rate_t *rate, uint64_t now_ms);

/**
 * @brief The largest object one read accepts: @p max_size, but never more than one frame of
 *        the slave's mailbox of @p mailbox_length bytes carries (its length less 16 bytes of
 *        mailbox and SDO headers), nor less than the 4 bytes of an expedited answer.
 *
 * So SOEM never segments the upload: its segment loop in ecx_SDOread neither stops when a
 * segment is lost (it would hold the acyclic lock for good) nor bounds the bytes it copies
 * by the object's size. A larger object fails with SOEM's "data container too small".
 */
int ecat_sdo_read_limit(int max_size, int mailbox_length);

/**
 * @brief Find the error SOEM pushed for one read, without popping it: the monitor thread
 *        still pops and logs it.
 *
 * Looks at the entries of @p ring pushed after @p head_before (the ring's head before the
 * read) for an SDO abort or a packet error of @p slave and @p index; the last one wins.
 * The caller holds the acyclic lock across the read and this call.
 *
 * @return true with the error in @p out, false when there is none.
 */
bool ecat_sdo_read_find_error(const ec_eringt *ring, int16 head_before, uint16 slave,
                              uint16 index, ec_errort *out);

/**
 * @brief The reply of "sdo-read".
 *
 * On success: {"status":"success","master":M,"slave":S,"index":I,"subindex":J,
 * "complete_access":false,"size":N,"data":"<hex>"}, the bytes as read (little-endian, as on
 * the wire). On failure: {"status":"error","message":"...", the same keys up to
 * "complete_access", "wkc":W, and "abort_code":"0x........" when the slave aborted}.
 *
 * @param data The bytes read; only read when @p res->wkc > 0.
 * @return A new object the caller owns, or NULL when out of memory.
 */
cJSON *ecat_sdo_read_reply(int master, int slave, const ecat_sdo_read_req_t *req,
                           const ecat_sdo_read_result_t *res, const uint8_t *data);

#endif /* EDOG_SDO_READ_H */
