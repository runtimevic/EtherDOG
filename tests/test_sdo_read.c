// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file test_sdo_read.c
 * @brief sdo-read without a bus: its parameters, the error SOEM pushed for the read, its reply,
 *        and the command with no master configured.
 */

#include "bus.h"
#include "sdo_read.h"
#include "unity.h"

#include <stdlib.h>
#include <string.h>

static char *reply;

void setUp(void)
{
    ecat_bus_init();
    reply = NULL;
}

void tearDown(void)
{
    free(reply);
}

static int parse(const char *params_json, ecat_sdo_read_req_t *req, char *err, size_t err_size)
{
    cJSON *params = cJSON_Parse(params_json);
    TEST_ASSERT_NOT_NULL_MESSAGE(params, params_json);
    int rc = ecat_sdo_read_parse(params, req, err, err_size);
    cJSON_Delete(params);
    return rc;
}

static void assert_refused(const char *params_json, const char *reason)
{
    ecat_sdo_read_req_t req;
    char err[160] = "";
    TEST_ASSERT_EQUAL_INT_MESSAGE(-1, parse(params_json, &req, err, sizeof(err)), params_json);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(err, reason), params_json);
}

/* Render @p obj (taking it) and keep the text in reply for the assertions. */
static const char *render(cJSON *obj)
{
    TEST_ASSERT_NOT_NULL(obj);
    free(reply);
    reply = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    TEST_ASSERT_NOT_NULL(reply);
    return reply;
}

static ec_errort sdo_abort(uint16 slave, uint16 index, uint8 subindex, uint32_t code)
{
    ec_errort e;
    memset(&e, 0, sizeof(e));
    e.Etype = EC_ERR_TYPE_SDO_ERROR;
    e.Slave = slave;
    e.Index = index;
    e.SubIdx = subindex;
    e.AbortCode = (int32)code;
    return e;
}

static void push(ec_eringt *ring, ec_errort e)
{
    ring->Error[ring->head] = e;
    ring->head = (int16)(ring->head + 1 > EC_MAXELIST ? 0 : ring->head + 1);
}

/* ---- parameters ---- */

void test_parse_defaults_to_a_plain_read_of_the_largest_size(void)
{
    ecat_sdo_read_req_t req;
    char err[160] = "";
    TEST_ASSERT_EQUAL_INT(0, parse("{\"index\":24641,\"subindex\":0}", &req, err, sizeof(err)));
    TEST_ASSERT_EQUAL_HEX16(0x6041, req.index);
    TEST_ASSERT_EQUAL_UINT8(0, req.subindex);
    TEST_ASSERT_FALSE(req.complete_access);
    TEST_ASSERT_EQUAL_INT(256, req.max_size);
    TEST_ASSERT_EQUAL_INT(100, req.timeout_ms);
}

void test_parse_takes_complete_access_and_max_size(void)
{
    ecat_sdo_read_req_t req;
    char err[160] = "";
    TEST_ASSERT_EQUAL_INT(0, parse("{\"index\":65535,\"subindex\":1,\"complete_access\":true,"
                                   "\"max_size\":1,\"timeout_ms\":500}", &req, err, sizeof(err)));
    TEST_ASSERT_EQUAL_HEX16(0xFFFF, req.index);
    TEST_ASSERT_EQUAL_UINT8(1, req.subindex);
    TEST_ASSERT_TRUE(req.complete_access);
    TEST_ASSERT_EQUAL_INT(1, req.max_size);
    TEST_ASSERT_EQUAL_INT(500, req.timeout_ms);
}

void test_parse_refuses_an_index_outside_0_to_0xFFFF(void)
{
    assert_refused("{\"subindex\":0}", "'index' must be an integer in 0..65535");
    assert_refused("{\"index\":-1,\"subindex\":0}", "'index' must be an integer in 0..65535");
    assert_refused("{\"index\":65536,\"subindex\":0}", "'index' must be an integer in 0..65535");
    assert_refused("{\"index\":1.5,\"subindex\":0}", "'index' must be an integer in 0..65535");
    assert_refused("{\"index\":\"0x6041\",\"subindex\":0}", "'index' must be an integer in 0..65535");
    assert_refused("{\"index\":1e300,\"subindex\":0}", "'index' must be an integer in 0..65535");
}

void test_parse_refuses_a_subindex_outside_0_to_255(void)
{
    assert_refused("{\"index\":4096}", "'subindex' must be an integer in 0..255");
    assert_refused("{\"index\":4096,\"subindex\":256}", "'subindex' must be an integer in 0..255");
    assert_refused("{\"index\":4096,\"subindex\":-1}", "'subindex' must be an integer in 0..255");
    assert_refused("{\"index\":4096,\"subindex\":0.5}", "'subindex' must be an integer in 0..255");
}

void test_parse_refuses_complete_access_past_subindex_1(void)
{
    /* SOEM would quietly read from subindex 1 instead. */
    assert_refused("{\"index\":4096,\"subindex\":2,\"complete_access\":true}",
                   "complete access reads from subindex 0 or 1");
    assert_refused("{\"index\":4096,\"subindex\":0,\"complete_access\":1}",
                   "'complete_access' must be a boolean");
}

void test_parse_refuses_a_max_size_outside_its_range(void)
{
    assert_refused("{\"index\":4096,\"subindex\":0,\"max_size\":0}", "'max_size' must be an integer in 1..256");
    assert_refused("{\"index\":4096,\"subindex\":0,\"max_size\":257}", "'max_size' must be an integer in 1..256");
    assert_refused("{\"index\":4096,\"subindex\":0,\"max_size\":2.5}", "'max_size' must be an integer in 1..256");
    assert_refused("{\"index\":4096,\"subindex\":0,\"max_size\":\"8\"}", "'max_size' must be an integer in 1..256");
}

void test_parse_refuses_a_timeout_outside_1_to_500_ms(void)
{
    /* The read holds the acyclic lock: recovery and the emergencies wait for it. */
    assert_refused("{\"index\":4096,\"subindex\":0,\"timeout_ms\":0}", "'timeout_ms' must be an integer in 1..500");
    assert_refused("{\"index\":4096,\"subindex\":0,\"timeout_ms\":501}", "'timeout_ms' must be an integer in 1..500");
    assert_refused("{\"index\":4096,\"subindex\":0,\"timeout_ms\":700000}", "'timeout_ms' must be an integer in 1..500");
    assert_refused("{\"index\":4096,\"subindex\":0,\"timeout_ms\":1.5}", "'timeout_ms' must be an integer in 1..500");
}

void test_parse_refuses_missing_params(void)
{
    ecat_sdo_read_req_t req;
    char err[160] = "";
    TEST_ASSERT_EQUAL_INT(-1, ecat_sdo_read_parse(NULL, &req, err, sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "'index' must be an integer"));
}

/* ---- the largest object one read accepts ---- */

void test_limit_is_max_size_when_it_fits_one_mailbox_frame(void)
{
    /* A 1024-byte mailbox carries 1024 - 16 bytes of an SDO in one frame. */
    TEST_ASSERT_EQUAL_INT(100, ecat_sdo_read_limit(100, 1024));
    TEST_ASSERT_EQUAL_INT(256, ecat_sdo_read_limit(256, 1024));
}

void test_limit_never_lets_soem_segment(void)
{
    TEST_ASSERT_EQUAL_INT(112, ecat_sdo_read_limit(256, 128));
    TEST_ASSERT_EQUAL_INT(48, ecat_sdo_read_limit(256, 64));
}

void test_limit_keeps_an_expedited_read_on_a_tiny_mailbox(void)
{
    /* Up to 4 bytes come in the SDO header itself. */
    TEST_ASSERT_EQUAL_INT(4, ecat_sdo_read_limit(256, 16));
    TEST_ASSERT_EQUAL_INT(2, ecat_sdo_read_limit(2, 0));
}

/* ---- reads per second ---- */

void test_rate_takes_20_reads_in_a_second_and_refuses_the_21st(void)
{
    ecat_sdo_read_rate_t rate;
    memset(&rate, 0, sizeof(rate));
    for (int i = 0; i < 20; i++)
        TEST_ASSERT_TRUE_MESSAGE(ecat_sdo_read_rate_take(&rate, 5000 + (uint64_t)i * 10), "within the limit");
    TEST_ASSERT_FALSE(ecat_sdo_read_rate_take(&rate, 5190));
    TEST_ASSERT_FALSE(ecat_sdo_read_rate_take(&rate, 5999));
}

void test_rate_takes_one_more_once_the_oldest_is_a_second_old(void)
{
    ecat_sdo_read_rate_t rate;
    memset(&rate, 0, sizeof(rate));
    for (int i = 0; i < 20; i++)
        TEST_ASSERT_TRUE(ecat_sdo_read_rate_take(&rate, 5000 + (uint64_t)i * 10));
    TEST_ASSERT_TRUE(ecat_sdo_read_rate_take(&rate, 6000));  /* the one at 5000 is out */
    TEST_ASSERT_FALSE(ecat_sdo_read_rate_take(&rate, 6005)); /* the one at 5010 is not */
    TEST_ASSERT_TRUE(ecat_sdo_read_rate_take(&rate, 6010));
}

void test_rate_from_a_master_that_just_started(void)
{
    /* Zeroed state and a clock near 0 (a machine that just booted): the first reads pass. */
    ecat_sdo_read_rate_t rate;
    memset(&rate, 0, sizeof(rate));
    TEST_ASSERT_TRUE(ecat_sdo_read_rate_take(&rate, 0));
    TEST_ASSERT_TRUE(ecat_sdo_read_rate_take(&rate, 1));
}

/* ---- the error SOEM pushed for the read ---- */

void test_find_error_takes_the_abort_of_this_slave_and_index_pushed_by_the_read(void)
{
    ec_eringt ring;
    memset(&ring, 0, sizeof(ring));
    push(&ring, sdo_abort(3, 0x6041, 0, 0x11111111)); /* before the read */
    int16 head_before = ring.head;
    push(&ring, sdo_abort(4, 0x6041, 0, 0x22222222)); /* another slave */
    push(&ring, sdo_abort(3, 0x6040, 0, 0x33333333)); /* another index */
    push(&ring, sdo_abort(3, 0x6041, 0, 0x06020000));

    ec_errort e;
    TEST_ASSERT_TRUE(ecat_sdo_read_find_error(&ring, head_before, 3, 0x6041, &e));
    TEST_ASSERT_EQUAL_HEX32(0x06020000, (uint32_t)e.AbortCode);
    /* nothing popped: the monitor still logs it */
    TEST_ASSERT_EQUAL_INT16(0, ring.tail);
}

void test_find_error_takes_a_packet_error_and_ignores_an_emergency(void)
{
    ec_eringt ring;
    memset(&ring, 0, sizeof(ring));
    int16 head_before = ring.head;
    ec_errort emcy;
    memset(&emcy, 0, sizeof(emcy));
    emcy.Etype = EC_ERR_TYPE_EMERGENCY;
    emcy.Slave = 3;
    push(&ring, emcy);

    ec_errort e;
    TEST_ASSERT_FALSE(ecat_sdo_read_find_error(&ring, head_before, 3, 0, &e));

    ec_errort small;
    memset(&small, 0, sizeof(small));
    small.Etype = EC_ERR_TYPE_PACKET_ERROR;
    small.Slave = 3;
    small.Index = 0x1018;
    small.ErrorCode = 3;
    push(&ring, small);
    TEST_ASSERT_TRUE(ecat_sdo_read_find_error(&ring, head_before, 3, 0x1018, &e));
    TEST_ASSERT_EQUAL_INT(EC_ERR_TYPE_PACKET_ERROR, e.Etype);
}

void test_find_error_follows_the_ring_around(void)
{
    ec_eringt ring;
    memset(&ring, 0, sizeof(ring));
    ring.head = EC_MAXELIST; /* the last slot */
    ring.tail = EC_MAXELIST;
    int16 head_before = ring.head;
    push(&ring, sdo_abort(5, 0x1018, 1, 0x44444444));
    push(&ring, sdo_abort(5, 0x1018, 1, 0x06090011));
    TEST_ASSERT_EQUAL_INT16(1, ring.head);

    ec_errort e;
    TEST_ASSERT_TRUE(ecat_sdo_read_find_error(&ring, head_before, 5, 0x1018, &e));
    TEST_ASSERT_EQUAL_HEX32(0x06090011, (uint32_t)e.AbortCode);
}

void test_find_error_with_nothing_pushed(void)
{
    ec_eringt ring;
    memset(&ring, 0, sizeof(ring));
    push(&ring, sdo_abort(3, 0x6041, 0, 0x06020000));
    ec_errort e;
    TEST_ASSERT_FALSE(ecat_sdo_read_find_error(&ring, ring.head, 3, 0x6041, &e));
}

/* ---- the reply ---- */

void test_reply_carries_the_bytes_in_hex_as_read(void)
{
    ecat_sdo_read_req_t req = { .index = 0x1018, .subindex = 1, .max_size = 256 };
    ecat_sdo_read_result_t res = { .wkc = 1, .size = 4, .limit = 256 };
    const uint8_t data[] = { 0x02, 0x00, 0x00, 0x00 };
    TEST_ASSERT_EQUAL_STRING("{\"status\":\"success\",\"master\":0,\"slave\":7,\"index\":4120,"
                             "\"subindex\":1,\"complete_access\":false,\"size\":4,\"data\":\"02000000\"}",
                             render(ecat_sdo_read_reply(0, 7, &req, &res, data)));

    const uint8_t two[] = { 0x37, 0xAB };
    res.size = 2;
    TEST_ASSERT_NOT_NULL(strstr(render(ecat_sdo_read_reply(0, 7, &req, &res, two)),
                                "\"size\":2,\"data\":\"37AB\""));
}

void test_reply_of_an_empty_object(void)
{
    ecat_sdo_read_req_t req = { .index = 0x2000, .max_size = 256 };
    ecat_sdo_read_result_t res = { .wkc = 1, .size = 0, .limit = 256 };
    TEST_ASSERT_NOT_NULL(strstr(render(ecat_sdo_read_reply(0, 1, &req, &res, NULL)),
                                "\"size\":0,\"data\":\"\""));
}

void test_reply_names_the_abort_code(void)
{
    ecat_sdo_read_req_t req = { .index = 0x32C0, .subindex = 2, .max_size = 256 };
    ecat_sdo_read_result_t res = { .wkc = 0, .has_error = true,
                                   .error = sdo_abort(9, 0x32C0, 2, 0x06020000) };
    const char *r = render(ecat_sdo_read_reply(0, 9, &req, &res, NULL));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(r, "\"status\":\"error\""), r);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(r, "\"message\":\"SDO 0x32C0:02 of slave 9: abort 0x06020000 "
                                           "(The object does not exist in the object directory)\""), r);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(r, "\"wkc\":0"), r);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(r, "\"abort_code\":\"0x06020000\""), r);
    TEST_ASSERT_NULL_MESSAGE(strstr(r, "\"data\""), r);
}

void test_reply_of_an_unknown_abort_code(void)
{
    ecat_sdo_read_req_t req = { .index = 0x2000, .max_size = 256 };
    ecat_sdo_read_result_t res = { .wkc = 0, .has_error = true,
                                   .error = sdo_abort(1, 0x2000, 0, 0x0BADC0DE) };
    const char *r = render(ecat_sdo_read_reply(0, 1, &req, &res, NULL));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(r, "abort 0x0BADC0DE (Unknown)"), r);
}

void test_reply_says_the_object_is_empty_or_larger_than_the_limit(void)
{
    ecat_sdo_read_req_t req = { .index = 0x1018, .max_size = 256 };
    ecat_sdo_read_result_t res = { .wkc = 0, .has_error = true, .limit = 112 };
    res.error.Etype = EC_ERR_TYPE_PACKET_ERROR;
    res.error.ErrorCode = 3;
    const char *r = render(ecat_sdo_read_reply(0, 1, &req, &res, NULL));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(r, "empty or larger than 112 bytes (max_size or one mailbox frame)"), r);
    TEST_ASSERT_NULL_MESSAGE(strstr(r, "abort_code"), r);
}

void test_reply_without_an_answer(void)
{
    ecat_sdo_read_req_t req = { .index = 0x6041, .max_size = 256 };
    ecat_sdo_read_result_t res = { .wkc = 0 };
    const char *r = render(ecat_sdo_read_reply(1, 2, &req, &res, NULL));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(r, "no answer from slave 2 within the time budget"), r);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(r, "\"wkc\":0"), r);
}

/* ---- the command, with no master configured ---- */

static const char *run(const char *json)
{
    free(reply);
    reply = ecat_bus_command(json);
    TEST_ASSERT_NOT_NULL(reply);
    return reply;
}

void test_command_needs_a_configured_master(void)
{
    TEST_ASSERT_NOT_NULL(strstr(run("{\"command\":\"sdo-read\",\"params\":{\"master\":0,\"slave\":1,"
                                    "\"index\":24641,\"subindex\":0}}"),
                                "master index out of range"));
    TEST_ASSERT_NOT_NULL(strstr(run("{\"command\":\"sdo-read\",\"params\":{\"master\":0}}"),
                                "must be numbers"));
}
