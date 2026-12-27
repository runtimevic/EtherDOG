// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file test_pdo_assign.c
 * @brief The PDO order that interpolated entries and routes depend on is verified on the device, or
 *        the bus does not start. Against the slave of fake_slave.h.
 */

#include "fake_slave.h"
#include "master.h"

static ecat_master_instance_t s_inst;
static edog_logger_t s_logger;
static ecat_slave_t s_slave;
static ecat_pdo_t s_rx_pdos[2];
static ecat_entry_ref_t s_target = {0x607A, 0};

void setUp(void)
{
    memset(&s_inst, 0, sizeof(s_inst));
    edog_logger_init(&s_logger, "TEST");
    fake_slave_start(&s_inst.ecx_context);

    memset(&s_slave, 0, sizeof(s_slave));
    memset(s_rx_pdos, 0, sizeof(s_rx_pdos));
    snprintf(s_rx_pdos[0].index, sizeof(s_rx_pdos[0].index), "0x1600");
    snprintf(s_rx_pdos[1].index, sizeof(s_rx_pdos[1].index), "0x1601");
    s_slave.position = SLAVE;
    s_slave.rx_pdos = s_rx_pdos;
    s_slave.rx_pdo_count = 2;
    s_slave.timeouts.sdo_timeout_ms = 50;
    s_slave.interpolate = &s_target;
    s_slave.interpolate_count = 1;
    s_inst.config.slaves = &s_slave;
    s_inst.config.slave_count = 1;
}

void tearDown(void)
{
    ecx_close(&s_inst.ecx_context);
    fake_slave_stop();
}

static int verify(void)
{
    return ecat_master_verify_pdo_assign(&s_inst, &s_logger);
}

void test_the_configured_order_passes(void)
{
    queue_sdo(1, 0x1C12, 0, 2, 1);
    queue_sdo(2, 0x1C12, 1, 0x1600, 2);
    queue_sdo(3, 0x1C12, 2, 0x1601, 2);
    TEST_ASSERT_EQUAL_INT(0, verify());
}

void test_another_order_does_not_start(void)
{
    queue_sdo(1, 0x1C12, 0, 2, 1);
    queue_sdo(2, 0x1C12, 1, 0x1601, 2);
    queue_sdo(3, 0x1C12, 2, 0x1600, 2);
    TEST_ASSERT_EQUAL_INT(-1, verify());
}

void test_one_lost_answer_is_read_again(void)
{
    queue_sdo(2, 0x1C12, 0, 2, 1); /* nothing answers the first request */
    queue_sdo(3, 0x1C12, 1, 0x1600, 2);
    queue_sdo(5, 0x1C12, 2, 0x1601, 2); /* nor the fourth */
    TEST_ASSERT_EQUAL_INT(0, verify());
}

void test_an_unreadable_count_does_not_start(void)
{
    TEST_ASSERT_EQUAL_INT(-1, verify());
}

void test_an_unreadable_pdo_does_not_start(void)
{
    queue_sdo(1, 0x1C12, 0, 2, 1);
    queue_sdo(2, 0x1C12, 1, 0x1600, 2);
    TEST_ASSERT_EQUAL_INT(-1, verify());
}

void test_a_modular_slave_or_one_without_coe_that_needs_it_does_not_start(void)
{
    s_slave.modular.present = true;
    TEST_ASSERT_EQUAL_INT(-1, verify());
    s_slave.modular.present = false;
    s_inst.ecx_context.slavelist[SLAVE].mbx_proto = 0;
    TEST_ASSERT_EQUAL_INT(-1, verify());
}

/* Nothing depends on its order: not read, whatever the slave is. */
void test_a_slave_nothing_depends_on_is_not_read(void)
{
    s_slave.interpolate_count = 0;
    TEST_ASSERT_EQUAL_INT(0, verify());
    s_slave.modular.present = true;
    TEST_ASSERT_EQUAL_INT(0, verify());
    TEST_ASSERT_EQUAL_INT(0, s_requests);
}
