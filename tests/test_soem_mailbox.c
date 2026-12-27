// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file test_soem_mailbox.c
 * @brief What an SDO read does when the slave's mailbox answer is not the expected one.
 *
 * SOEM's real mailbox code against the slave of fake_slave.h.
 */

#include "fake_slave.h"

#define OBJECT 0x6041
#define TIMEOUT_US 100000

static ecx_contextt s_ctx;

void setUp(void)
{
    memset(&s_ctx, 0, sizeof(s_ctx));
    fake_slave_start(&s_ctx);
}

void tearDown(void)
{
    ecx_close(&s_ctx);
    fake_slave_stop();
}

static int read_object(void *buf, int *size)
{
    return ecx_SDOread(&s_ctx, SLAVE, OBJECT, 0, FALSE, size, buf, TIMEOUT_US);
}

/* Pops SOEM's error list until an entry of @p type; false when there is none. */
static bool find_error(ec_err_type type, ec_errort *e)
{
    while (ecx_poperror(&s_ctx, e)) {
        if (e->Etype == type)
            return true;
    }
    return false;
}

void test_the_fake_slave_answers_an_sdo_read(void)
{
    queue_sdo(1, OBJECT, 0, 0x0637, 2);
    uint16 value = 0;
    int size = sizeof(value);
    TEST_ASSERT_EQUAL_INT(1, read_object(&value, &size));
    TEST_ASSERT_EQUAL_INT(2, size);
    TEST_ASSERT_EQUAL_HEX16(0x0637, etohs(value));
}

/* Autonomy-Logic/EtherDOG#27: SOEM before 2.0.1 went on with a NULL mailbox and crashed. */
void test_a_mailbox_error_before_the_answer_does_not_crash(void)
{
    const uint8 error[4] = {0x01, 0x00, 0x02, 0x00}; /* type 1, detail 2: unsupported protocol */
    queue_message(1, ECT_MBXT_ERR, sizeof(error), error, sizeof(error));
    queue_sdo(1, OBJECT, 0, 0x0637, 2);
    uint16 value = 0;
    int size = sizeof(value);
    TEST_ASSERT_EQUAL_INT(1, read_object(&value, &size));
    TEST_ASSERT_EQUAL_HEX16(0x0637, etohs(value));
    ec_errort e;
    TEST_ASSERT_TRUE(find_error(EC_ERR_TYPE_MBX_ERROR, &e));
    TEST_ASSERT_EQUAL_HEX16(2, e.ErrorCode);
}

/* SOEM before 2.0.1 looked for it in the wrong place and took the emergency for the answer. */
void test_an_emergency_before_the_answer_is_reported_and_the_read_goes_on(void)
{
    const uint8 emergency[10] = {0x00, 0x10, 0x86, 0x81, 0x01};
    queue_message(1, ECT_MBXT_COE, sizeof(emergency), emergency, sizeof(emergency));
    queue_sdo(1, OBJECT, 0, 0x0637, 2);
    uint16 value = 0;
    int size = sizeof(value);
    TEST_ASSERT_EQUAL_INT(1, read_object(&value, &size));
    TEST_ASSERT_EQUAL_HEX16(0x0637, etohs(value));
    ec_errort e;
    TEST_ASSERT_TRUE(find_error(EC_ERR_TYPE_EMERGENCY, &e));
    TEST_ASSERT_EQUAL_HEX16(0x8186, e.ErrorCode);
}

/* A slave that announces 8 bytes and sends 4 + 20 must not write past the caller's 8. */
void test_a_segmented_answer_larger_than_announced_stays_in_the_buffer(void)
{
    uint8 first[14] = {0x00, 0x30, 0x41, OBJECT & 0xFF, OBJECT >> 8, 0x00, 8, 0, 0, 0,
                       0xA1, 0xA2, 0xA3, 0xA4};
    queue_message(1, ECT_MBXT_COE, sizeof(first), first, sizeof(first));
    uint8 segment[23] = {0x00, 0x30, 0x01}; /* last segment, 20 bytes */
    memset(segment + 3, 0xEE, 20);
    queue_message(1, ECT_MBXT_COE, sizeof(segment), segment, sizeof(segment));

    struct {
        uint8 data[8];
        uint8 after[32];
    } b;
    memset(&b, 0x55, sizeof(b));
    int size = sizeof(b.data);
    int wkc = read_object(b.data, &size);
    TEST_ASSERT_EACH_EQUAL_HEX8(0x55, b.after, sizeof(b.after));
    TEST_ASSERT_LESS_OR_EQUAL_INT(0, wkc);
    TEST_ASSERT_EQUAL_INT(8, size);
}

/* Error 21 of SOEM: the message says it is longer than the slave's mailbox. */
void test_a_length_beyond_the_mailbox_is_rejected(void)
{
    const uint8 body[10] = {0x00, 0x30, 0x41, OBJECT & 0xFF, OBJECT >> 8, 0x00, 4};
    queue_message(1, ECT_MBXT_COE, 0xFFF0, body, sizeof(body));
    uint32 value = 0;
    int size = sizeof(value);
    TEST_ASSERT_LESS_OR_EQUAL_INT(0, read_object(&value, &size));
    ec_errort e;
    TEST_ASSERT_TRUE(find_error(EC_ERR_TYPE_PACKET_ERROR, &e));
    TEST_ASSERT_EQUAL_UINT16(21, e.ErrorCode);
}

/* SOEM 2.0.1 gives an empty object as "does not fit" (error 3); sdo_read.c words it so. */
void test_an_empty_object_is_an_error(void)
{
    const uint8 body[10] = {0x00, 0x30, 0x41, OBJECT & 0xFF, OBJECT >> 8, 0x00, 0, 0, 0, 0};
    queue_message(1, ECT_MBXT_COE, sizeof(body), body, sizeof(body));
    uint32 value = 0;
    int size = sizeof(value);
    TEST_ASSERT_LESS_OR_EQUAL_INT(0, read_object(&value, &size));
    ec_errort e;
    TEST_ASSERT_TRUE(find_error(EC_ERR_TYPE_PACKET_ERROR, &e));
    TEST_ASSERT_EQUAL_UINT16(3, e.ErrorCode);
}
