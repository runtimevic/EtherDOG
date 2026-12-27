// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file test_master_close.c
 * @brief Closing the master logs what SOEM noted: on a failed start nothing else does.
 */

#include "fake_slave.h"
#include "log.h"
#include "master.h"

static ecat_master_instance_t s_inst;
static edog_logger_t s_logger;

void setUp(void)
{
    memset(&s_inst, 0, sizeof(s_inst));
    snprintf(s_inst.name, sizeof(s_inst.name), "m0");
    edog_logger_init(&s_logger, "TEST");
    fake_slave_start(&s_inst.ecx_context);
    s_inst.soem_initialized = 1;
}

void tearDown(void)
{
    fake_slave_stop();
}

void test_the_abort_code_of_a_failed_sdo_is_logged_on_close(void)
{
    const uint8 abort[10] = {0x00, 0x20, 0x80, 0x60, 0x60, 0x00, 0x30, 0x00, 0x09, 0x06};
    queue_message(1, ECT_MBXT_COE, sizeof(abort), abort, sizeof(abort));
    uint8 mode = 8;
    TEST_ASSERT_LESS_OR_EQUAL_INT(0, ecx_SDOwrite(&s_inst.ecx_context, SLAVE, 0x6060, 0, FALSE, 1,
                                                  &mode, 50000));

    uint64_t first = edog_log_next_id();
    ecat_master_close(&s_inst, &s_logger);
    edog_log_entry_t entries[16];
    int n = edog_log_query(first, EDOG_LOG_WARN, entries, 16);
    int found = 0;
    for (int i = 0; i < n; i++) {
        if (strstr(entries[i].message, "SDO slave=1 index=0x6060:0 abort=0x06090030"))
            found++;
    }
    TEST_ASSERT_EQUAL_INT(1, found);
}
