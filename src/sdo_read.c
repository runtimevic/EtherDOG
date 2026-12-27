// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file sdo_read.c
 * @brief The "sdo-read" control command without the bus: parameters, error and reply.
 */

#include "sdo_read.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* SOEM's packet error code for "data container too small for type" (ecx_SDOread). Since v2.0.1
 * also for an object that announces 0 bytes, e.g. an empty string. */
#define SOEM_PACKET_ERROR_TOO_SMALL 3

/* Bytes of one mailbox frame that are not SDO data: mailbox header (6), CoE header (2),
 * command (1), index (2), subindex (1) and the object's size (4). */
#define SDO_FRAME_OVERHEAD 16

/* An expedited answer carries up to 4 bytes inside the SDO header itself. */
#define SDO_EXPEDITED_BYTES 4

/* An integer in lo..hi; false for anything else (a string, a fraction, NaN, out of range). */
static bool get_int(const cJSON *item, int lo, int hi, int *out)
{
    if (!cJSON_IsNumber(item))
        return false;
    double v = item->valuedouble;
    if (!(v >= (double)lo && v <= (double)hi) || v != (double)(int)v)
        return false;
    *out = (int)v;
    return true;
}

int ecat_sdo_read_parse(const cJSON *params, ecat_sdo_read_req_t *req, char *err,
                        size_t err_size)
{
    memset(req, 0, sizeof(*req));
    const cJSON *ij = cJSON_GetObjectItemCaseSensitive(params, "index");
    const cJSON *sj = cJSON_GetObjectItemCaseSensitive(params, "subindex");
    const cJSON *cj = cJSON_GetObjectItemCaseSensitive(params, "complete_access");
    const cJSON *mj = cJSON_GetObjectItemCaseSensitive(params, "max_size");
    const cJSON *tj = cJSON_GetObjectItemCaseSensitive(params, "timeout_ms");

    int index = 0;
    int subindex = 0;
    int max_size = ECAT_SDO_READ_MAX_BYTES;
    int timeout_ms = ECAT_SDO_READ_DEFAULT_TIMEOUT_MS;
    if (!get_int(ij, 0, 0xFFFF, &index)) {
        snprintf(err, err_size, "'index' must be an integer in 0..65535");
        return -1;
    }
    if (!get_int(sj, 0, 0xFF, &subindex)) {
        snprintf(err, err_size, "'subindex' must be an integer in 0..255");
        return -1;
    }
    if (cj != NULL && !cJSON_IsBool(cj)) {
        snprintf(err, err_size, "'complete_access' must be a boolean");
        return -1;
    }
    bool complete_access = cJSON_IsTrue(cj);
    /* SOEM would read a higher one from subindex 1 without saying so. */
    if (complete_access && subindex > 1) {
        snprintf(err, err_size, "complete access reads from subindex 0 or 1");
        return -1;
    }
    if (mj != NULL && !get_int(mj, 1, ECAT_SDO_READ_MAX_BYTES, &max_size)) {
        snprintf(err, err_size, "'max_size' must be an integer in 1..%d", ECAT_SDO_READ_MAX_BYTES);
        return -1;
    }
    if (tj != NULL && !get_int(tj, 1, ECAT_SDO_READ_MAX_TIMEOUT_MS, &timeout_ms)) {
        snprintf(err, err_size, "'timeout_ms' must be an integer in 1..%d",
                 ECAT_SDO_READ_MAX_TIMEOUT_MS);
        return -1;
    }

    req->index = (uint16_t)index;
    req->subindex = (uint8_t)subindex;
    req->complete_access = complete_access;
    req->max_size = max_size;
    req->timeout_ms = timeout_ms;
    return 0;
}

bool ecat_sdo_read_rate_take(ecat_sdo_read_rate_t *rate, uint64_t now_ms)
{
    /* Full: at_ms[next] is the oldest of the last ECAT_SDO_READ_RATE_PER_S reads. */
    if (rate->count >= ECAT_SDO_READ_RATE_PER_S && now_ms < rate->at_ms[rate->next] + 1000u)
        return false;
    rate->at_ms[rate->next] = now_ms;
    rate->next = (rate->next + 1) % ECAT_SDO_READ_RATE_PER_S;
    if (rate->count < ECAT_SDO_READ_RATE_PER_S)
        rate->count++;
    return true;
}

int ecat_sdo_read_limit(int max_size, int mailbox_length)
{
    int one_frame = mailbox_length - SDO_FRAME_OVERHEAD;
    if (one_frame < SDO_EXPEDITED_BYTES)
        one_frame = SDO_EXPEDITED_BYTES;
    return max_size < one_frame ? max_size : one_frame;
}

bool ecat_sdo_read_find_error(const ec_eringt *ring, int16 head_before, uint16 slave,
                              uint16 index, ec_errort *out)
{
    bool found = false;
    /* At most the ring's size: SOEM's head wraps from EC_MAXELIST back to 0. */
    int i = head_before;
    for (int n = 0; n <= EC_MAXELIST && i != ring->head; n++) {
        if (i < 0 || i > EC_MAXELIST)
            break;
        const ec_errort *e = &ring->Error[i];
        if ((e->Etype == EC_ERR_TYPE_SDO_ERROR || e->Etype == EC_ERR_TYPE_PACKET_ERROR) &&
            e->Slave == slave && e->Index == index) {
            *out = *e;
            found = true;
        }
        i = i + 1 > EC_MAXELIST ? 0 : i + 1;
    }
    return found;
}

/* The keys every reply carries after "status" (and "message"). False when out of memory. */
static bool add_request(cJSON *resp, int master, int slave, const ecat_sdo_read_req_t *req)
{
    return cJSON_AddNumberToObject(resp, "master", master) != NULL &&
           cJSON_AddNumberToObject(resp, "slave", slave) != NULL &&
           cJSON_AddNumberToObject(resp, "index", req->index) != NULL &&
           cJSON_AddNumberToObject(resp, "subindex", req->subindex) != NULL &&
           cJSON_AddBoolToObject(resp, "complete_access", req->complete_access) != NULL;
}

static cJSON *success_reply(int master, int slave, const ecat_sdo_read_req_t *req, int size,
                            const uint8_t *data)
{
    char *hex = malloc((size_t)size * 2u + 1u);
    if (hex == NULL)
        return NULL;
    for (int i = 0; i < size; i++)
        snprintf(hex + 2 * i, 3, "%02X", data[i]);
    hex[2 * size] = '\0';

    cJSON *resp = cJSON_CreateObject();
    bool ok = resp != NULL && cJSON_AddStringToObject(resp, "status", "success") != NULL &&
              add_request(resp, master, slave, req) &&
              cJSON_AddNumberToObject(resp, "size", size) != NULL &&
              cJSON_AddStringToObject(resp, "data", hex) != NULL;
    free(hex);
    if (!ok) {
        cJSON_Delete(resp);
        return NULL;
    }
    return resp;
}

static cJSON *error_reply(int master, int slave, const ecat_sdo_read_req_t *req,
                          const ecat_sdo_read_result_t *res)
{
    char what[40];
    snprintf(what, sizeof(what), "SDO 0x%04X:%02X of slave %d", (unsigned)req->index,
             (unsigned)req->subindex, slave);
    char message[200];
    char abort_code[12] = "";
    if (res->has_error && res->error.Etype == EC_ERR_TYPE_SDO_ERROR) {
        uint32_t code = (uint32_t)res->error.AbortCode;
        snprintf(abort_code, sizeof(abort_code), "0x%08X", (unsigned)code);
        snprintf(message, sizeof(message), "%s: abort %s (%s)", what, abort_code,
                 ec_sdoerror2string(code));
    } else if (res->has_error && res->error.ErrorCode == SOEM_PACKET_ERROR_TOO_SMALL) {
        snprintf(message, sizeof(message),
                 "%s: the object is empty or larger than %d bytes (max_size or one mailbox frame)",
                 what, res->limit);
    } else if (res->has_error) {
        snprintf(message, sizeof(message), "%s: unexpected answer (packet error %u)", what,
                 (unsigned)res->error.ErrorCode);
    } else if (res->wkc > 0) {
        snprintf(message, sizeof(message), "%s: SOEM returned %d bytes, outside 0..%d", what,
                 res->size, res->limit);
    } else {
        snprintf(message, sizeof(message), "%s: no answer from slave %d within the time budget",
                 what, slave);
    }

    cJSON *resp = cJSON_CreateObject();
    bool ok = resp != NULL && cJSON_AddStringToObject(resp, "status", "error") != NULL &&
              cJSON_AddStringToObject(resp, "message", message) != NULL &&
              add_request(resp, master, slave, req) &&
              cJSON_AddNumberToObject(resp, "wkc", res->wkc) != NULL &&
              (abort_code[0] == '\0' ||
               cJSON_AddStringToObject(resp, "abort_code", abort_code) != NULL);
    if (!ok) {
        cJSON_Delete(resp);
        return NULL;
    }
    return resp;
}

cJSON *ecat_sdo_read_reply(int master, int slave, const ecat_sdo_read_req_t *req,
                           const ecat_sdo_read_result_t *res, const uint8_t *data)
{
    bool read = res->wkc > 0 && !res->has_error;
    /* The size is SOEM's; never read past the buffer the caller gave it. */
    if (read && res->size >= 0 && res->size <= res->limit && res->limit <= req->max_size &&
        (data != NULL || res->size == 0))
        return success_reply(master, slave, req, res->size, data);
    return error_reply(master, slave, req, res);
}
