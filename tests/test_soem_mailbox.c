// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file test_soem_mailbox.c
 * @brief What an SDO read does when the slave's mailbox answer is not the expected one.
 *
 * Runs SOEM's real mailbox and Linux socket code against a fake slave at the other end of a local
 * socket pair: no network interface, no privileges. The slave answers one FPRD/FPWR datagram per
 * frame and keeps a short queue of mailbox messages.
 */

#include "soem/soem.h"
#include "unity.h"

#include <pthread.h>
#include <stdbool.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define SLAVE 1
#define SLAVE_ADDR 0x1001
#define MBX_LEN 64
#define MBX_OUT 0x1000
#define MBX_IN 0x1080
#define MBX_HEADER 6
#define QUEUE 4
#define OBJECT 0x6041
#define TIMEOUT_US 100000

typedef struct {
    uint8 frame[MBX_LEN];
} message_t;

static ecx_contextt s_ctx;
static int s_slave_fd;
static pthread_t s_thread;

/* Scripted before the read, then used by the slave thread only. */
static message_t s_queue[QUEUE];
static int s_queued;
static int s_sent;
static bool s_requested; /* the answers wait for the master's request */
static uint8 s_repeat;   /* 0x080E, where the master toggles the repeat request */

static void put16(uint8 *p, unsigned v)
{
    p[0] = (uint8)(v & 0xFF);
    p[1] = (uint8)((v >> 8) & 0xFF);
}

/* Queue a message: @p length as the slave claims it, @p body as it sends it. */
static void queue_message(uint8 type, uint16 length, const uint8 *body, size_t body_size)
{
    TEST_ASSERT_TRUE(s_queued < QUEUE);
    TEST_ASSERT_TRUE(body_size <= MBX_LEN - MBX_HEADER);
    uint8 *m = s_queue[s_queued++].frame;
    memset(m, 0, MBX_LEN);
    put16(m, length);
    m[5] = type;
    memcpy(m + MBX_HEADER, body, body_size);
}

static void queue_expedited_u16(uint16 value)
{
    uint8 b[10] = {0x00, 0x30, 0x4B, OBJECT & 0xFF, OBJECT >> 8, 0x00};
    put16(b + 6, value);
    queue_message(ECT_MBXT_COE, sizeof(b), b, sizeof(b));
}

/* Answers one datagram; the working counter says whether the slave took part. */
static uint16 serve(uint8 command, uint16 ado, uint8 *data, uint16 length)
{
    bool full = s_requested && s_sent < s_queued;
    if (command == EC_CMD_FPWR) {
        if (ado == ECT_REG_SM1STAT && length == 2)
            s_repeat = data[1];
        else if (ado == MBX_OUT)
            s_requested = true;
        return 1;
    }
    if (command != EC_CMD_FPRD)
        return 0;
    switch (ado) {
    case ECT_REG_SM1STAT:
        data[0] = full ? 0x08 : 0x00;
        if (length > 1)
            data[1] = s_repeat;
        return 1;
    case ECT_REG_SM1CONTR:
        data[0] = s_repeat & 0x02;
        return 1;
    case MBX_IN:
        if (!full || length != MBX_LEN)
            return 0;
        memcpy(data, s_queue[s_sent++].frame, MBX_LEN);
        return 1;
    default:
        return 0;
    }
}

static void *slave_thread(void *arg)
{
    (void)arg;
    uint8 buf[EC_BUFSIZE];
    ssize_t n;
    while ((n = recv(s_slave_fd, buf, sizeof(buf), 0)) > 0) {
        ec_comt h;
        if ((size_t)n < ETH_HEADERSIZE + sizeof(h) + EC_WKCSIZE)
            continue;
        memcpy(&h, buf + ETH_HEADERSIZE, sizeof(h));
        uint16 length = etohs(h.dlength) & 0x07FF;
        uint8 *data = buf + ETH_HEADERSIZE + sizeof(h);
        if ((size_t)n < ETH_HEADERSIZE + sizeof(h) + length + EC_WKCSIZE)
            continue;
        put16(data + length, etohs(h.ADP) == SLAVE_ADDR
                                 ? serve(h.command, etohs(h.ADO), data, length) : 0);
        if (send(s_slave_fd, buf, (size_t)n, 0) != n)
            break;
    }
    return NULL;
}

/* What ecx_setupnic does, with a socket pair in place of the raw socket. */
static void open_port(ecx_portt *port, int fd)
{
    TEST_ASSERT_EQUAL_INT(0, pthread_mutex_init(&port->getindex_mutex, NULL));
    TEST_ASSERT_EQUAL_INT(0, pthread_mutex_init(&port->tx_mutex, NULL));
    TEST_ASSERT_EQUAL_INT(0, pthread_mutex_init(&port->rx_mutex, NULL));
    port->sockhandle = fd;
    port->redstate = 0; /* ECT_RED_NONE, private to nicdrv.c: one cable, no redundancy */
    port->stack.sock = &port->sockhandle;
    port->stack.txbuf = &port->txbuf;
    port->stack.txbuflength = &port->txbuflength;
    port->stack.tempbuf = &port->tempinbuf;
    port->stack.rxbuf = &port->rxbuf;
    port->stack.rxbufstat = &port->rxbufstat;
    port->stack.rxsa = &port->rxsa;
    for (int i = 0; i < EC_MAXBUF; i++) {
        ec_setupheader(&port->txbuf[i]);
        port->rxbufstat[i] = EC_BUF_EMPTY;
    }
}

void setUp(void)
{
    memset(&s_ctx, 0, sizeof(s_ctx));
    s_queued = 0;
    s_sent = 0;
    s_requested = false;
    s_repeat = 0;

    int fds[2];
    TEST_ASSERT_EQUAL_INT(0, socketpair(AF_UNIX, SOCK_SEQPACKET, 0, fds));
    s_slave_fd = fds[1];
    open_port(&s_ctx.port, fds[0]);
    ecx_initmbxpool(&s_ctx);
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&s_thread, NULL, slave_thread, NULL));

    s_ctx.slavecount = 1;
    ec_slavet *s = &s_ctx.slavelist[SLAVE];
    s->configadr = SLAVE_ADDR;
    s->state = EC_STATE_PRE_OP;
    s->mbx_l = MBX_LEN;
    s->mbx_rl = MBX_LEN;
    s->mbx_wo = MBX_OUT;
    s->mbx_ro = MBX_IN;
    s->mbx_proto = ECT_MBXPROT_COE;
}

void tearDown(void)
{
    ecx_close(&s_ctx); /* the slave thread sees the end of the pair and exits */
    pthread_join(s_thread, NULL);
    close(s_slave_fd);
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
    queue_expedited_u16(0x0637);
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
    queue_message(ECT_MBXT_ERR, sizeof(error), error, sizeof(error));
    queue_expedited_u16(0x0637);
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
    queue_message(ECT_MBXT_COE, sizeof(emergency), emergency, sizeof(emergency));
    queue_expedited_u16(0x0637);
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
    queue_message(ECT_MBXT_COE, sizeof(first), first, sizeof(first));
    uint8 segment[23] = {0x00, 0x30, 0x01}; /* last segment, 20 bytes */
    memset(segment + 3, 0xEE, 20);
    queue_message(ECT_MBXT_COE, sizeof(segment), segment, sizeof(segment));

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
    queue_message(ECT_MBXT_COE, 0xFFF0, body, sizeof(body));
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
    queue_message(ECT_MBXT_COE, sizeof(body), body, sizeof(body));
    uint32 value = 0;
    int size = sizeof(value);
    TEST_ASSERT_LESS_OR_EQUAL_INT(0, read_object(&value, &size));
    ec_errort e;
    TEST_ASSERT_TRUE(find_error(EC_ERR_TYPE_PACKET_ERROR, &e));
    TEST_ASSERT_EQUAL_UINT16(3, e.ErrorCode);
}
