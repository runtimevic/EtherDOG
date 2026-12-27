// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file test_layout_data.c
 * @brief Layout walk and data session round trips over a fake mapped master.
 */

#include "config.h"
#include "data.h"
#include "dgram.h"
#include "etherdog_protocol.h"
#include "layout.h"
#include "unity.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static ecat_master_instance_t inst;
static edog_logger_t logger;
static int client_fd = -1;
static char client_path[108];
static char server[160];
static const char *STATE_DIR = "/tmp";

/* PDO entries are heap-allocated; the fixture pre-allocates each PDO's
 * entries slot before add_entry() populates it. */
static void add_entry(ecat_pdo_t *pdo, const char *index, uint8_t sub, uint8_t bits,
                      ecat_data_type_t type)
{
    TEST_ASSERT_TRUE(pdo->entry_count < pdo->entry_capacity);
    ecat_pdo_entry_t *e = &pdo->entries[pdo->entry_count++];
    snprintf(e->index, sizeof(e->index), "%s", index);
    e->subindex = sub;
    e->bit_length = bits;
    e->parsed_type = type;
}

/* An active FMMU of the slave, as SOEM leaves it: @p type 1 reads (inputs), 2 writes (outputs). */
static void set_fmmu(int i, uint8 type, uint16 phys, uint16 bytes, uint8 start_bit, uint8 end_bit)
{
    ec_fmmut *f = &inst.ecx_context.slavelist[1].FMMU[i];
    f->PhysStart = htoes(phys);
    f->LogLength = htoes(bytes);
    f->LogStartbit = start_bit;
    f->LogEndbit = end_bit;
    f->FMMUtype = type;
    f->FMMUactive = 1;
}

/* One slave: RxPDO = 1 bit + 7 bit pad (1 byte out), TxPDO = one 16-bit word (2 bytes in). */
void setUp(void)
{
    memset(&inst, 0, sizeof(inst));
    edog_logger_init(&logger, "TEST");
    snprintf(inst.name, sizeof(inst.name), "m0");
    inst.config.master.cycle_time_us = 1000;

    /* Allocate 1 slave with 1 RxPDO (2 entries: 1 real + 1 padding), 1 TxPDO (1 entry). */
    inst.config.slaves = (ecat_slave_t *)calloc(1, sizeof(ecat_slave_t));
    TEST_ASSERT_NOT_NULL(inst.config.slaves);
    inst.config.slave_capacity = 1;
    inst.config.slave_count = 1;

    ecat_slave_t *s = &inst.config.slaves[0];
    s->position = 1;
    snprintf(s->name, sizeof(s->name), "dev");

    s->rx_pdos = (ecat_pdo_t *)calloc(1, sizeof(ecat_pdo_t));
    TEST_ASSERT_NOT_NULL(s->rx_pdos);
    s->rx_pdo_capacity = 1;
    s->rx_pdo_count = 1;
    s->rx_pdos[0].entries = (ecat_pdo_entry_t *)calloc(2, sizeof(ecat_pdo_entry_t));
    TEST_ASSERT_NOT_NULL(s->rx_pdos[0].entries);
    s->rx_pdos[0].entry_capacity = 2;
    snprintf(s->rx_pdos[0].index, sizeof(s->rx_pdos[0].index), "0x1600");
    add_entry(&s->rx_pdos[0], "0x7000", 1, 1, ECAT_DTYPE_BOOL);
    add_entry(&s->rx_pdos[0], "0x0000", 0, 7, ECAT_DTYPE_PAD);

    s->tx_pdos = (ecat_pdo_t *)calloc(1, sizeof(ecat_pdo_t));
    TEST_ASSERT_NOT_NULL(s->tx_pdos);
    s->tx_pdo_capacity = 1;
    s->tx_pdo_count = 1;
    s->tx_pdos[0].entries = (ecat_pdo_entry_t *)calloc(1, sizeof(ecat_pdo_entry_t));
    TEST_ASSERT_NOT_NULL(s->tx_pdos[0].entries);
    s->tx_pdos[0].entry_capacity = 1;
    snprintf(s->tx_pdos[0].index, sizeof(s->tx_pdos[0].index), "0x1A00");
    add_entry(&s->tx_pdos[0], "0x6000", 1, 16, ECAT_DTYPE_UINT16);

    /* Allocate the iomap buffer directly (we skip master_open_and_scan in this fake master). */
    inst.iomap = (uint8_t *)calloc(16, 1);
    TEST_ASSERT_NOT_NULL(inst.iomap);
    inst.iomap_capacity = 16;
    inst.iomap_used_size = 3;

    inst.soem_initialized = 1;
    inst.ecx_context.slavecount = 1;
    inst.ecx_context.grouplist[0].outputs = inst.iomap;
    inst.ecx_context.grouplist[0].inputs = inst.iomap + 1;
    inst.ecx_context.grouplist[0].Obytes = 1;
    inst.ecx_context.grouplist[0].Ibytes = 2;
    inst.ecx_context.slavelist[1].outputs = inst.iomap;
    inst.ecx_context.slavelist[1].inputs = inst.iomap + 1;
    /* What SOEM maps for the slave: exactly the configured PDOs (8 bits out, 16 in). */
    inst.ecx_context.slavelist[1].Obits = 8;
    inst.ecx_context.slavelist[1].Ibits = 16;
    set_fmmu(0, 2, 0x1100, 1, 0, 7);
    set_fmmu(1, 1, 0x1180, 2, 0, 7);

    TEST_ASSERT_EQUAL_INT(0, ecat_data_init(&inst));
}

void tearDown(void)
{
    ecat_data_destroy(&inst);
    /* Release the per-master heap state (iomap, slaves_snapshot, config, layout). */
    ecat_master_instance_destroy(&inst);
    edog_dgram_close(client_fd, client_path);
    client_fd = -1;
    client_path[0] = '\0';
}

/* The spec only picks the family; the client binds its own address. */
static void open_client(const char *family_spec, char *endpoint, size_t size)
{
    edog_dgram_peer_t family;
    char err[128];
    TEST_ASSERT_EQUAL_INT(0, edog_dgram_parse(family_spec, &family, err, sizeof(err)));
    client_fd = edog_dgram_open(&family, STATE_DIR, 99, client_path, sizeof(client_path),
                                endpoint, size, err, sizeof(err));
    TEST_ASSERT_TRUE_MESSAGE(client_fd >= 0, err);
}

static void send_outputs(const char *server, uint64_t session, uint32_t seq, uint8_t flags,
                         const uint8_t *payload, uint16_t len)
{
    uint8_t frame[EDOG_FRAME_HEADER_SIZE + 16];
    edog_frame_header_t h = { EDOG_PROTOCOL_VERSION, EDOG_FRAME_OUTPUTS, 0, flags, session, seq, len, 0 };
    edog_frame_encode_header(frame, &h);
    memcpy(frame + EDOG_FRAME_HEADER_SIZE, payload, len);

    edog_dgram_peer_t to;
    char err[128];
    TEST_ASSERT_EQUAL_INT(0, edog_dgram_parse(server, &to, err, sizeof(err)));
    TEST_ASSERT_TRUE(edog_dgram_send(client_fd, frame, EDOG_FRAME_HEADER_SIZE + len, &to) > 0);
}

static ssize_t recv_frame(uint8_t *buf, size_t size)
{
    edog_dgram_peer_t any = { .family = -1 };
    bool from_peer = false;
    for (int i = 0; i < 100; i++) {
        ssize_t n = edog_dgram_recv(client_fd, buf, size, &any, &from_peer);
        if (n >= 0)
            return n;
        usleep(1000);
    }
    return -1;
}

/* --- layout ------------------------------------------------------------------------------ */

void test_layout_publishes_entries_and_skips_padding(void)
{
    TEST_ASSERT_EQUAL_INT(0, ecat_layout_build(&inst, &logger));
    TEST_ASSERT_EQUAL_UINT32(1, inst.layout.output_bytes);
    TEST_ASSERT_EQUAL_UINT32(2, inst.layout.input_bytes);
    TEST_ASSERT_EQUAL_INT(2, inst.layout.entry_count);
    TEST_ASSERT_TRUE(inst.layout.entries[0].is_output);
    TEST_ASSERT_EQUAL_STRING("0x7000", inst.layout.entries[0].entry_index);
    TEST_ASSERT_EQUAL_UINT32(0, inst.layout.entries[0].bit_offset);
    TEST_ASSERT_FALSE(inst.layout.entries[1].is_output);
    TEST_ASSERT_EQUAL_UINT32(0, inst.layout.entries[1].bit_offset);
    TEST_ASSERT_EQUAL_UINT8(16, inst.layout.entries[1].bit_length);
}

void test_layout_fails_when_slave_missing(void)
{
    inst.ecx_context.slavecount = 0;
    TEST_ASSERT_EQUAL_INT(-1, ecat_layout_build(&inst, &logger));
}

/* The layout walks the configured PDOs from the slave's start bit: a configuration whose size
 * is not what the device maps would put entries on other bits, silently. Each refusal is checked
 * by its log line, so another reason for -1 cannot pass these tests. */
static int size_errors_since(uint64_t first, const char *direction)
{
    edog_log_entry_t entries[16];
    int n = edog_log_query(first, EDOG_LOG_ERROR, entries, 16);
    int found = 0;
    for (int i = 0; i < n; i++) {
        if (strstr(entries[i].message, "differ in size") && strstr(entries[i].message, direction))
            found++;
    }
    return found;
}

static void assert_refused_by_size(const char *direction)
{
    uint64_t first = edog_log_next_id();
    TEST_ASSERT_EQUAL_INT(-1, ecat_layout_build(&inst, &logger));
    TEST_ASSERT_EQUAL_INT(1, size_errors_since(first, direction));
}
void test_layout_fails_when_configured_inputs_are_shorter_than_mapped(void)
{
    inst.ecx_context.slavelist[1].Ibits = 24;
    assert_refused_by_size("input bits");
}

void test_layout_fails_when_configured_inputs_are_longer_than_mapped(void)
{
    inst.ecx_context.slavelist[1].Ibits = 8;
    assert_refused_by_size("input bits");
}

void test_layout_fails_when_configured_outputs_differ_from_mapped(void)
{
    inst.ecx_context.slavelist[1].Obits = 16;
    assert_refused_by_size("output bits");
}

void test_layout_fails_when_configured_pdos_have_nothing_mapped(void)
{
    inst.ecx_context.slavelist[1].Ibits = 0;
    inst.ecx_context.slavelist[1].inputs = NULL;
    assert_refused_by_size("input bits");
}

/* Padding counts: the RxPDO is 1 bit + 7 bits of padding, the 8 bits the device maps. */
void test_layout_counts_padding_in_the_configured_size(void)
{
    TEST_ASSERT_EQUAL_UINT8(7, inst.config.slaves[0].rx_pdos[0].entries[1].bit_length);
    TEST_ASSERT_EQUAL_INT(0, ecat_layout_build(&inst, &logger));
}

/* A direction without configured PDOs publishes nothing, so whatever the device maps there is
 * not compared (a slave kept on the bus only for its identity, or read through other entries). */
void test_layout_does_not_check_a_direction_without_configured_pdos(void)
{
    inst.config.slaves[0].tx_pdo_count = 0;
    inst.ecx_context.slavelist[1].Ibits = 48;
    TEST_ASSERT_EQUAL_INT(0, ecat_layout_build(&inst, &logger));
    TEST_ASSERT_EQUAL_INT(1, inst.layout.entry_count);
}

/* SOEM takes a slave's size from its assignment and then maps it with FMMUs, 4 at most here: what
 * does not fit is left unmapped, and the slave's data would run over the next slave's. */
static void assert_refused_by_fmmu(const char *direction)
{
    uint64_t first = edog_log_next_id();
    TEST_ASSERT_EQUAL_INT(-1, ecat_layout_build(&inst, &logger));
    edog_log_entry_t entries[4];
    TEST_ASSERT_EQUAL_INT(1, edog_log_query(first, EDOG_LOG_ERROR, entries, 4));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(entries[0].message, "FMMU"), entries[0].message);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(entries[0].message, direction), entries[0].message);
}

void test_layout_fails_when_the_fmmus_do_not_cover_a_direction(void)
{
    set_fmmu(1, 1, 0x1180, 1, 0, 7);
    assert_refused_by_fmmu("8 of its 16 input bits");
    set_fmmu(1, 1, 0x1180, 2, 0, 7);
    inst.ecx_context.slavelist[1].FMMU[0].FMMUactive = 0;
    assert_refused_by_fmmu("0 of its 8 output bits");
}

void test_layout_adds_up_the_fmmus_of_a_direction(void)
{
    set_fmmu(1, 1, 0x1180, 1, 0, 7);
    set_fmmu(2, 1, 0x1200, 1, 0, 7);
    TEST_ASSERT_EQUAL_INT(0, ecat_layout_build(&inst, &logger));
}

/* The mailbox status SOEM also maps into the inputs is not process data. */
void test_layout_does_not_count_the_mailbox_status_fmmu(void)
{
    set_fmmu(1, 1, 0x1180, 1, 0, 7);
    set_fmmu(2, 1, ECT_REG_SM1STAT, 1, 0, 7);
    assert_refused_by_fmmu("8 of its 16 input bits");
}

/* A slave of less than a byte has Obytes 0 and shares bytes: 4 bits from bit 6 take 2 bytes. */
void test_layout_counts_the_bits_of_a_bit_slave(void)
{
    ecat_pdo_t *rx = &inst.config.slaves[0].rx_pdos[0];
    rx->entries[1].bit_length = 3;
    inst.ecx_context.slavelist[1].Obits = 4;
    inst.ecx_context.slavelist[1].Obytes = 0;
    inst.ecx_context.slavelist[1].Ostartbit = 6;
    set_fmmu(0, 2, 0x1100, 2, 6, 1);
    TEST_ASSERT_EQUAL_INT(0, ecat_layout_build(&inst, &logger));
    set_fmmu(0, 2, 0x1100, 1, 6, 7);
    assert_refused_by_fmmu("2 of its 4 output bits");
}

/* --- data session ------------------------------------------------------------------------ */

/* Cygwin AF_UNIX datagrams carry no sender path, so the session cannot verify the peer */
#if defined(__CYGWIN__)
#define DEFAULT_UDP true
#else
#define DEFAULT_UDP false
#endif

static void round_trip(bool udp)
{
    TEST_ASSERT_EQUAL_INT(0, ecat_layout_build(&inst, &logger));
    char endpoint[160], err[256];
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, ecat_data_alloc_buffers(&inst, err, sizeof(err)), err);
    uint64_t session = 0;
    open_client(udp ? "udp:127.0.0.1:1" : "unix:/unused", endpoint, sizeof(endpoint));
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, ecat_data_open(&inst, 0, endpoint, STATE_DIR, server,
                                                    sizeof(server), &session, err, sizeof(err)), err);
    TEST_ASSERT_TRUE(session != 0);

    inst.iomap[1] = 0x34;
    inst.iomap[2] = 0x12;
    ecat_data_publish_inputs(&inst, 0, 3, true, true);

    uint8_t buf[256];
    ssize_t n = recv_frame(buf, sizeof(buf));
    edog_frame_header_t h;
    TEST_ASSERT_TRUE(edog_frame_decode_header(buf, (size_t)n, &h));
    TEST_ASSERT_EQUAL_UINT8(EDOG_FRAME_INPUTS, h.kind);
    TEST_ASSERT_EQUAL_UINT64(session, h.session);
    TEST_ASSERT_EQUAL_UINT16(2, h.payload_len);
    TEST_ASSERT_EQUAL_UINT16(3, h.wkc);
    TEST_ASSERT_EQUAL_HEX8(EDOG_FLAG_VALID | EDOG_FLAG_WKC_OK, h.flags);
    TEST_ASSERT_EQUAL_HEX8(0x34, buf[EDOG_FRAME_HEADER_SIZE]);
    TEST_ASSERT_EQUAL_HEX8(0x12, buf[EDOG_FRAME_HEADER_SIZE + 1]);

    uint8_t out = 0x01;
    send_outputs(server, session, 1, EDOG_FLAG_VALID, &out, 1);
    usleep(2000);
    ecat_data_apply_outputs(&inst, 0);
    TEST_ASSERT_EQUAL_HEX8(0x01, inst.iomap[0]);
}

void test_data_round_trip_unix(void)
{
#if defined(__CYGWIN__)
    TEST_IGNORE_MESSAGE("AF_UNIX peer check unsupported on Cygwin");
#endif
    round_trip(false);
}

void test_data_round_trip_udp(void)
{
    round_trip(true);
}

void test_data_drops_wrong_session_and_old_sequence(void)
{
    round_trip(DEFAULT_UDP);

    uint8_t out = 0x00;
    send_outputs(server, inst.data.session + 1, 2, EDOG_FLAG_VALID, &out, 1);
    send_outputs(server, inst.data.session, 1, EDOG_FLAG_VALID, &out, 1);
    usleep(2000);
    ecat_data_apply_outputs(&inst, 0);
    TEST_ASSERT_EQUAL_HEX8(0x01, inst.iomap[0]);
    TEST_ASSERT_EQUAL_UINT64(2, atomic_load(&inst.data.frames_dropped));
}

void test_data_watchdog_zeroes_outputs(void)
{
    round_trip(DEFAULT_UDP);
    for (int i = 0; i < (ECAT_DATA_TIMEOUT_MS * 1000) / 1000 + 1; i++)
        ecat_data_apply_outputs(&inst, 0);
    TEST_ASSERT_EQUAL_HEX8(0x00, inst.iomap[0]);
    TEST_ASSERT_EQUAL_UINT64(1, atomic_load(&inst.data.watchdog_trips));
}

void test_data_rejects_non_loopback_udp(void)
{
    TEST_ASSERT_EQUAL_INT(0, ecat_layout_build(&inst, &logger));
    char server[160], err[256];
    TEST_ASSERT_EQUAL_INT(0, ecat_data_alloc_buffers(&inst, err, sizeof(err)));
    uint64_t session;
    TEST_ASSERT_EQUAL_INT(-1, ecat_data_open(&inst, 0, "udp:10.0.0.1:5000", STATE_DIR, server,
                                             sizeof(server), &session, err, sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "loopback"));
}

void test_frame_header_rejects_bad_magic_and_length(void)
{
    uint8_t frame[EDOG_FRAME_HEADER_SIZE + 2] = { 0 };
    edog_frame_header_t h = { EDOG_PROTOCOL_VERSION, EDOG_FRAME_INPUTS, 0, 0, 7, 1, 2, 0 };
    edog_frame_encode_header(frame, &h);
    edog_frame_header_t out;
    TEST_ASSERT_TRUE(edog_frame_decode_header(frame, sizeof(frame), &out));
    TEST_ASSERT_FALSE(edog_frame_decode_header(frame, sizeof(frame) - 1, &out));
    frame[0] = 'X';
    TEST_ASSERT_FALSE(edog_frame_decode_header(frame, sizeof(frame), &out));
}

/* --- frame buffers ----------------------------------------------------------------------- */

void test_data_open_refused_before_buffers_exist(void)
{
    TEST_ASSERT_EQUAL_INT(0, ecat_layout_build(&inst, &logger));
    char endpoint[160], server_ep[160], err[256];
    uint64_t session = 0;
    open_client("udp:127.0.0.1:1", endpoint, sizeof(endpoint));
    TEST_ASSERT_EQUAL_INT(-1, ecat_data_open(&inst, 0, endpoint, STATE_DIR, server_ep,
                                             sizeof(server_ep), &session, err, sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "start the bus"));
}

void test_data_buffers_follow_the_layout_and_free_twice(void)
{
    TEST_ASSERT_EQUAL_INT(0, ecat_layout_build(&inst, &logger));
    char err[256];
    for (int round = 0; round < 2; round++) {
        TEST_ASSERT_EQUAL_INT(0, ecat_data_alloc_buffers(&inst, err, sizeof(err)));
        TEST_ASSERT_EQUAL_UINT32(EDOG_FRAME_HEADER_SIZE + 1 + 1, (uint32_t)inst.data.rx_buf_size);
        TEST_ASSERT_EQUAL_UINT32(EDOG_FRAME_HEADER_SIZE + 2, (uint32_t)inst.data.tx_buf_size);
        TEST_ASSERT_NOT_NULL(inst.data.rx_latest);
        ecat_data_free_buffers(&inst);
        ecat_data_free_buffers(&inst);
        TEST_ASSERT_NULL(inst.data.rx_buf);
        TEST_ASSERT_NULL(inst.data.tx_buf);
    }
}

void test_data_image_above_the_old_4096_byte_cap_is_accepted(void)
{
    inst.layout.output_bytes = 6000;
    inst.layout.input_bytes = 9000;
    char err[256];
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, ecat_data_alloc_buffers(&inst, err, sizeof(err)), err);
    TEST_ASSERT_EQUAL_UINT32(EDOG_FRAME_HEADER_SIZE + 9000, (uint32_t)inst.data.tx_buf_size);
}

void test_data_image_above_the_frame_payload_is_refused(void)
{
    inst.layout.output_bytes = EDOG_FRAME_MAX_PAYLOAD + 1;
    char err[256];
    TEST_ASSERT_EQUAL_INT(-1, ecat_data_alloc_buffers(&inst, err, sizeof(err)));
    TEST_ASSERT_NOT_NULL(strstr(err, "frame payload"));
    TEST_ASSERT_NULL(inst.data.rx_buf);
}

void test_layout_refuses_an_image_above_the_frame_payload(void)
{
    inst.ecx_context.grouplist[0].Ibytes = EDOG_FRAME_MAX_PAYLOAD + 1;
    TEST_ASSERT_EQUAL_INT(-1, ecat_layout_build(&inst, &logger));
}

void test_data_drops_an_oversized_output_frame(void)
{
    round_trip(DEFAULT_UDP);
    /* Larger than the receive buffer: truncated, so the length check drops it. */
    uint8_t big[5] = { 0 };
    send_outputs(server, inst.data.session, 2, EDOG_FLAG_VALID, big, sizeof(big));
    usleep(2000);
    ecat_data_apply_outputs(&inst, 0);
    TEST_ASSERT_EQUAL_HEX8(0x01, inst.iomap[0]);
    TEST_ASSERT_EQUAL_UINT64(1, atomic_load(&inst.data.frames_dropped));
}

/* ---- what apply_outputs reports to the outputs the master writes itself (outputs.h) ---- */

void test_apply_outputs_ShouldReportNewValidNoneAndZeroed(void)
{
    round_trip(DEFAULT_UDP); /* one valid frame applied */
    TEST_ASSERT_EQUAL_INT(ECAT_OUT_NONE, ecat_data_apply_outputs(&inst, 0));

    uint8_t out = 0x01;
    send_outputs(server, inst.data.session, 2, EDOG_FLAG_VALID, &out, 1);
    usleep(2000);
    TEST_ASSERT_EQUAL_INT(ECAT_OUT_NEW_VALID, ecat_data_apply_outputs(&inst, 0));

    send_outputs(server, inst.data.session, 3, 0, &out, 1); /* not VALID */
    usleep(2000);
    TEST_ASSERT_EQUAL_INT(ECAT_OUT_ZEROED, ecat_data_apply_outputs(&inst, 0));
    TEST_ASSERT_EQUAL_INT(ECAT_OUT_ZEROED, ecat_data_apply_outputs(&inst, 0)); /* still zero */

    send_outputs(server, inst.data.session, 4, EDOG_FLAG_VALID, &out, 1);
    usleep(2000);
    TEST_ASSERT_EQUAL_INT(ECAT_OUT_NEW_VALID, ecat_data_apply_outputs(&inst, 0));
}

void test_apply_outputs_Watchdog_ShouldReportZeroedEveryCycle(void)
{
    round_trip(DEFAULT_UDP);
    for (int i = 0; i < (ECAT_DATA_TIMEOUT_MS * 1000) / 1000 + 1; i++)
        (void)ecat_data_apply_outputs(&inst, 0);
    TEST_ASSERT_EQUAL_INT(ECAT_OUT_ZEROED, ecat_data_apply_outputs(&inst, 0));
    TEST_ASSERT_EQUAL_INT(ECAT_OUT_ZEROED, ecat_data_apply_outputs(&inst, 0));
}

void test_apply_outputs_ClosedSession_ShouldReportZeroedEveryCycle(void)
{
    round_trip(DEFAULT_UDP);
    ecat_data_close(&inst);
    TEST_ASSERT_EQUAL_INT(ECAT_OUT_ZEROED, ecat_data_apply_outputs(&inst, 0));
    TEST_ASSERT_EQUAL_INT(ECAT_OUT_ZEROED, ecat_data_apply_outputs(&inst, 0));
}

void test_apply_outputs_LockHeld_ShouldReportLockBusy(void)
{
    round_trip(DEFAULT_UDP);
    TEST_ASSERT_EQUAL_INT(0, pthread_mutex_lock(&inst.data.lock));
    TEST_ASSERT_EQUAL_INT(ECAT_OUT_LOCK_BUSY, ecat_data_apply_outputs(&inst, 0));
    TEST_ASSERT_EQUAL_INT(0, pthread_mutex_unlock(&inst.data.lock));
}

/* #619: a control thread stuck with the session lock must not leave the last outputs (and, with
 * routes, live FSoE frames) on the bus for ever: past the output timeout the region goes to zero,
 * as when the client goes quiet. */
void test_apply_outputs_LockHeldPastTheTimeout_ShouldZeroTheOutputs(void)
{
    round_trip(DEFAULT_UDP); /* 0x01 applied */
    TEST_ASSERT_EQUAL_HEX8(0x01, inst.iomap[0]);
    const int timeout = (ECAT_DATA_TIMEOUT_MS * 1000) / 1000;
    int busy = 0;
    ecat_out_event_t last = ECAT_OUT_NONE;
    /* Hold the lock only around the calls: an assertion failing with it held would deadlock
     * tearDown. */
    TEST_ASSERT_EQUAL_INT(0, pthread_mutex_lock(&inst.data.lock));
    for (int i = 0; i < timeout + 1; i++) {
        last = ecat_data_apply_outputs(&inst, 0);
        if (last == ECAT_OUT_LOCK_BUSY)
            busy++;
    }
    uint8_t during = inst.iomap[0];
    TEST_ASSERT_EQUAL_INT(0, pthread_mutex_unlock(&inst.data.lock));
    TEST_ASSERT_EQUAL_INT(ECAT_OUT_ZEROED, last);
    TEST_ASSERT_EQUAL_HEX8(0x00, during);
    TEST_ASSERT_EQUAL_INT(timeout, busy);
    /* lock free again, no new frame: still zero */
    TEST_ASSERT_EQUAL_INT(ECAT_OUT_ZEROED, ecat_data_apply_outputs(&inst, 0));
    TEST_ASSERT_EQUAL_HEX8(0x00, inst.iomap[0]);
}

/* After the outputs were zeroed because the lock was held past the timeout, the frames the client
 * sent meanwhile are stale: they are dropped, and only a frame sent after the lock is free again
 * reaches the bus. */
void test_apply_outputs_FramesQueuedWhileTheLockWasHeld_ShouldBeDropped(void)
{
    round_trip(DEFAULT_UDP); /* 0x01 applied, sequence 1 */
    const int timeout = (ECAT_DATA_TIMEOUT_MS * 1000) / 1000;
    uint8_t out = 0x01;
    TEST_ASSERT_EQUAL_INT(0, pthread_mutex_lock(&inst.data.lock));
    for (int i = 0; i < timeout + 1; i++)
        (void)ecat_data_apply_outputs(&inst, 0);
    send_outputs(server, inst.data.session, 2, EDOG_FLAG_VALID, &out, 1); /* queued, stale */
    usleep(2000);
    TEST_ASSERT_EQUAL_INT(0, pthread_mutex_unlock(&inst.data.lock));

    TEST_ASSERT_EQUAL_INT(ECAT_OUT_ZEROED, ecat_data_apply_outputs(&inst, 0));
    TEST_ASSERT_EQUAL_HEX8(0x00, inst.iomap[0]);

    send_outputs(server, inst.data.session, 3, EDOG_FLAG_VALID, &out, 1); /* fresh */
    usleep(2000);
    TEST_ASSERT_EQUAL_INT(ECAT_OUT_NEW_VALID, ecat_data_apply_outputs(&inst, 0));
    TEST_ASSERT_EQUAL_HEX8(0x01, inst.iomap[0]);
}
