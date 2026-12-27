// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file fake_slave.h
 * @brief A fake EtherCAT slave with a CoE mailbox at the other end of a local socket pair, for one
 *        test program.
 *
 * Runs SOEM's real mailbox and Linux socket code: no network interface, no privileges. The slave
 * answers one FPRD/FPWR datagram per frame and keeps a short queue of mailbox messages.
 */

#ifndef EDOG_TEST_FAKE_SLAVE_H
#define EDOG_TEST_FAKE_SLAVE_H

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
#define QUEUE 8

typedef struct {
    uint8 frame[MBX_LEN];
    int after; /* answers the master's request number @p after, counted from 1 */
} message_t;

static int s_slave_fd;
static pthread_t s_thread;

/* Scripted before the read, then used by the slave thread only. */
static message_t s_queue[QUEUE];
static int s_queued;
static int s_sent;
static int s_requests;   /* mailbox requests seen; one with no message for it goes unanswered */
static uint8 s_repeat;   /* 0x080E, where the master toggles the repeat request */

static void put16(uint8 *p, unsigned v)
{
    p[0] = (uint8)(v & 0xFF);
    p[1] = (uint8)((v >> 8) & 0xFF);
}

/* Queue a message for the request number @p after: @p length as the slave claims it, @p body as it
 * sends it. */
static void queue_message(int after, uint8 type, uint16 length, const uint8 *body, size_t body_size)
{
    TEST_ASSERT_TRUE(s_queued < QUEUE);
    TEST_ASSERT_TRUE(body_size <= MBX_LEN - MBX_HEADER);
    s_queue[s_queued].after = after;
    uint8 *m = s_queue[s_queued++].frame;
    memset(m, 0, MBX_LEN);
    put16(m, length);
    m[5] = type;
    memcpy(m + MBX_HEADER, body, body_size);
}

/* An expedited SDO answer of 1, 2 or 4 bytes. */
static void queue_sdo(int after, uint16 index, uint8 sub, uint32 value, int size)
{
    uint8 b[10] = {0x00, 0x30, size == 1 ? 0x4F : size == 2 ? 0x4B : 0x43, index & 0xFF, index >> 8, sub};
    put16(b + 6, value & 0xFFFF);
    put16(b + 8, value >> 16);
    queue_message(after, ECT_MBXT_COE, sizeof(b), b, sizeof(b));
}

/* Answers one datagram; the working counter says whether the slave took part. */
static uint16 serve(uint8 command, uint16 ado, uint8 *data, uint16 length)
{
    bool full = s_sent < s_queued && s_requests >= s_queue[s_sent].after;
    if (command == EC_CMD_FPWR) {
        if (ado == ECT_REG_SM1STAT && length == 2)
            s_repeat = data[1];
        else if (ado == MBX_OUT)
            s_requests++;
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

/* @p ctx, zeroed by the caller, gets the slave at position SLAVE. */
static void fake_slave_start(ecx_contextt *ctx)
{
    s_queued = 0;
    s_sent = 0;
    s_requests = 0;
    s_repeat = 0;

    int fds[2];
    TEST_ASSERT_EQUAL_INT(0, socketpair(AF_UNIX, SOCK_SEQPACKET, 0, fds));
    s_slave_fd = fds[1];
    open_port(&ctx->port, fds[0]);
    ecx_initmbxpool(ctx);
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&s_thread, NULL, slave_thread, NULL));

    ctx->slavecount = 1;
    ec_slavet *s = &ctx->slavelist[SLAVE];
    s->configadr = SLAVE_ADDR;
    s->state = EC_STATE_PRE_OP;
    s->mbx_l = MBX_LEN;
    s->mbx_rl = MBX_LEN;
    s->mbx_wo = MBX_OUT;
    s->mbx_ro = MBX_IN;
    s->mbx_proto = ECT_MBXPROT_COE;
}

/* After ecx_close: the slave thread sees the end of the pair and exits. */
static void fake_slave_stop(void)
{
    pthread_join(s_thread, NULL);
    close(s_slave_fd);
}

#endif /* EDOG_TEST_FAKE_SLAVE_H */
