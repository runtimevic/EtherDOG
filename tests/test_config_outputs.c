// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

/**
 * @file test_config_outputs.c
 * @brief Parsing and load-time validation of the outputs the master writes itself:
 *        master.interpolation, slaves[].interpolate and master.routes.
 */

#include "config.h"
#include "unity.h"

#include <stdio.h>
#include <string.h>

static const char *TMPFILE = "test_config_outputs_tmp.json";

/* Static: ecat_master_instance_t is multi-MB. */
static ecat_master_instance_t g_instances[ECAT_MAX_MASTERS];

void setUp(void)
{
    memset(g_instances, 0, sizeof(g_instances));
}

void tearDown(void)
{
    for (int i = 0; i < ECAT_MAX_MASTERS; i++)
        ecat_config_destroy(&g_instances[i].config);
    remove(TMPFILE);
}

/* A supply (5) feeding two axes (6, 7). @p master_extra goes inside "master", @p axis_extra
 * inside slave 7. Both may be "" or start with a comma. */
static int parse(const char *master_extra, const char *axis_extra)
{
    char json[4096];
    int n = snprintf(json, sizeof(json),
        "[{\"name\": \"m\", \"protocol\": \"ETHERCAT\", \"config\": {"
        " \"master\": {\"interface\": \"eth0\", \"cycle_time_us\": 1000%s},"
        " \"slaves\": ["
        "  {\"position\": 5, \"name\": \"psu\", \"vendor_id\": \"0x2\", \"product_code\": \"0x1\","
        "   \"rx_pdos\": [],"
        "   \"tx_pdos\": [{\"index\": \"0x1A00\", \"entries\": ["
        "     {\"index\": \"0x6000\", \"subindex\": 1, \"bit_length\": 16, \"data_type\": \"UINT16\"}]},"
        "    {\"index\": \"0x1A01\", \"entries\": ["
        "     {\"index\": \"0x6001\", \"subindex\": 1, \"bit_length\": 32, \"data_type\": \"UINT32\"},"
        "     {\"index\": \"0x6001\", \"subindex\": 2, \"bit_length\": 32, \"data_type\": \"UINT32\"}]}]},"
        "  {\"position\": 6, \"name\": \"ax6\", \"vendor_id\": \"0x2\", \"product_code\": \"0x3\","
        "   \"rx_pdos\": [{\"index\": \"0x1600\", \"entries\": ["
        "     {\"index\": \"0x2C00\", \"subindex\": 1, \"bit_length\": 16, \"data_type\": \"UINT16\"}]}],"
        "   \"tx_pdos\": []},"
        "  {\"position\": 7, \"name\": \"ax7\", \"vendor_id\": \"0x2\", \"product_code\": \"0x3\","
        "   \"rx_pdos\": ["
        "    {\"index\": \"0x1600\", \"entries\": ["
        "     {\"index\": \"0x2C00\", \"subindex\": 1, \"bit_length\": 16, \"data_type\": \"UINT16\"}]},"
        "    {\"index\": \"0x1620\", \"entries\": ["
        "     {\"index\": \"0x6040\", \"subindex\": 0, \"bit_length\": 16, \"data_type\": \"UINT16\"}]},"
        "    {\"index\": \"0x1623\", \"entries\": ["
        "     {\"index\": \"0x607A\", \"subindex\": 0, \"bit_length\": 32, \"data_type\": \"INT32\"},"
        "     {\"index\": \"0x60FF\", \"subindex\": 0, \"bit_length\": 32, \"data_type\": \"INT32\"}]},"
        "    {\"index\": \"0x1624\", \"entries\": ["
        "     {\"index\": \"0x60B2\", \"subindex\": 0, \"bit_length\": 32, \"data_type\": \"REAL32\"}]}],"
        "   \"tx_pdos\": [{\"index\": \"0x1A20\", \"entries\": ["
        "     {\"index\": \"0x6064\", \"subindex\": 0, \"bit_length\": 32, \"data_type\": \"INT32\"}]}]%s}"
        " ], \"diagnostics\": {}}}]",
        master_extra, axis_extra);
    TEST_ASSERT_TRUE(n > 0 && (size_t)n < sizeof(json));
    FILE *fp = fopen(TMPFILE, "w");
    TEST_ASSERT_NOT_NULL(fp);
    fputs(json, fp);
    fclose(fp);
    int count = 0;
    return ecat_config_parse_all(TMPFILE, g_instances, ECAT_MAX_MASTERS, &count);
}

static const char *INTERP = ", \"interpolation\": {\"sample_period_us\": 20000}";
static const char *AXIS_607A = ", \"interpolate\": [{\"index\": \"0x607A\", \"subindex\": 0}]";
static const char *ROUTE_PSM =
    ", \"routes\": [{\"from\": {\"position\": 5, \"pdo\": \"0x1A00\"},"
    " \"to\": [{\"position\": 7, \"pdo\": \"0x1600\"}, {\"position\": 6, \"pdo\": \"0x1600\"}]}]";

static const ecat_config_t *cfg(void)
{
    return &g_instances[0].config;
}

/* ---- accepted ---- */

void test_outputs_NoneConfigured_ShouldStillParse(void)
{
    TEST_ASSERT_EQUAL_INT(ECAT_CONFIG_OK, parse("", ""));
    TEST_ASSERT_EQUAL_INT(0, cfg()->master.route_count);
    TEST_ASSERT_EQUAL_UINT32(0, cfg()->master.interp_sample_period_us);
}

void test_outputs_Interpolation_ShouldParseWithItsDefaults(void)
{
    TEST_ASSERT_EQUAL_INT(ECAT_CONFIG_OK, parse(INTERP, AXIS_607A));
    TEST_ASSERT_EQUAL_UINT32(20000, cfg()->master.interp_sample_period_us);
    TEST_ASSERT_EQUAL_UINT32(1, cfg()->master.interp_extra_cycles);
    const ecat_slave_t *ax = &cfg()->slaves[2];
    TEST_ASSERT_EQUAL_INT(1, ax->interpolate_count);
    TEST_ASSERT_EQUAL_HEX16(0x607A, ax->interpolate[0].index);
    TEST_ASSERT_EQUAL_UINT8(0, ax->interpolate[0].subindex);
}

void test_outputs_ExtraCycles_ShouldBeRead(void)
{
    TEST_ASSERT_EQUAL_INT(ECAT_CONFIG_OK,
        parse(", \"interpolation\": {\"sample_period_us\": 20000, \"extra_cycles\": 2}", AXIS_607A));
    TEST_ASSERT_EQUAL_UINT32(2, cfg()->master.interp_extra_cycles);
}

void test_outputs_RouteFanOut_ShouldExpandToOneRoutePerDestination(void)
{
    TEST_ASSERT_EQUAL_INT(ECAT_CONFIG_OK, parse(ROUTE_PSM, ""));
    TEST_ASSERT_EQUAL_INT(2, cfg()->master.route_count);
    const ecat_route_t *r = cfg()->master.routes;
    TEST_ASSERT_EQUAL_INT(5, r[0].from_position);
    TEST_ASSERT_EQUAL_HEX16(0x1A00, r[0].from_pdo);
    TEST_ASSERT_EQUAL_INT(7, r[0].to_position);
    TEST_ASSERT_EQUAL_HEX16(0x1600, r[0].to_pdo);
    TEST_ASSERT_EQUAL_INT(6, r[1].to_position);
}

void test_outputs_RouteToASingleObject_ShouldBeAccepted(void)
{
    TEST_ASSERT_EQUAL_INT(ECAT_CONFIG_OK,
        parse(", \"routes\": [{\"from\": {\"position\": 5, \"pdo\": \"0x1A00\"},"
              " \"to\": {\"position\": 7, \"pdo\": \"0x1600\"}}]", ""));
    TEST_ASSERT_EQUAL_INT(1, cfg()->master.route_count);
}

/* ---- interpolation rejected ---- */

void test_outputs_InterpolateWithoutPeriod_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK, parse("", AXIS_607A));
}

void test_outputs_PeriodWithoutInterpolatedEntry_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK, parse(INTERP, ""));
}

void test_outputs_PeriodShorterThanTwoCycles_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(", \"interpolation\": {\"sample_period_us\": 1999}", AXIS_607A));
}

void test_outputs_PeriodOfTheDataTimeout_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(", \"interpolation\": {\"sample_period_us\": 100000}", AXIS_607A));
}

void test_outputs_ExtraCyclesOutOfRange_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(", \"interpolation\": {\"sample_period_us\": 20000, \"extra_cycles\": -1}", AXIS_607A));
    tearDown();
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(", \"interpolation\": {\"sample_period_us\": 20000, \"extra_cycles\": 11}", AXIS_607A));
}

void test_outputs_PeriodNotAnInteger_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(", \"interpolation\": {\"sample_period_us\": 20000.5}", AXIS_607A));
}

void test_outputs_InterpolatedEntryNotAnOutput_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(INTERP, ", \"interpolate\": [{\"index\": \"0x6064\", \"subindex\": 0}]"));
}

void test_outputs_InterpolatedEntryNot32Bits_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(INTERP, ", \"interpolate\": [{\"index\": \"0x6040\", \"subindex\": 0}]"));
}

void test_outputs_InterpolatedEntryNotAnInteger_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(INTERP, ", \"interpolate\": [{\"index\": \"0x60B2\", \"subindex\": 0}]"));
}

void test_outputs_PeriodAboveHalfTheDataTimeout_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(", \"interpolation\": {\"sample_period_us\": 50001}", AXIS_607A));
    tearDown();
    TEST_ASSERT_EQUAL_INT(ECAT_CONFIG_OK,
        parse(", \"interpolation\": {\"sample_period_us\": 50000}", AXIS_607A));
}

void test_outputs_InterpolatedEntryTwice_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(INTERP, ", \"interpolate\": [{\"index\": \"0x607A\", \"subindex\": 0},"
                      " {\"index\": \"0x607a\", \"subindex\": 0}]"));
}

void test_outputs_InterpolatedEntryMalformed_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(INTERP, ", \"interpolate\": [{\"index\": \"607A\", \"subindex\": 0}]"));
    tearDown();
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK, parse(INTERP, ", \"interpolate\": {\"index\": \"0x607A\"}"));
}

/* ---- routes rejected ---- */

void test_outputs_RouteFromAnUnknownSlave_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(", \"routes\": [{\"from\": {\"position\": 9, \"pdo\": \"0x1A00\"},"
              " \"to\": [{\"position\": 7, \"pdo\": \"0x1600\"}]}]", ""));
}

void test_outputs_RouteFromAnRxPdo_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(", \"routes\": [{\"from\": {\"position\": 6, \"pdo\": \"0x1600\"},"
              " \"to\": [{\"position\": 7, \"pdo\": \"0x1600\"}]}]", ""));
}

void test_outputs_RouteToATxPdo_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(", \"routes\": [{\"from\": {\"position\": 5, \"pdo\": \"0x1A00\"},"
              " \"to\": [{\"position\": 7, \"pdo\": \"0x1A20\"}]}]", ""));
}

void test_outputs_RouteOfDifferentSizes_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(", \"routes\": [{\"from\": {\"position\": 5, \"pdo\": \"0x1A00\"},"
              " \"to\": [{\"position\": 7, \"pdo\": \"0x1623\"}]}]", ""));
}

void test_outputs_RouteDestinationTwice_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(", \"routes\": [{\"from\": {\"position\": 5, \"pdo\": \"0x1A00\"},"
              " \"to\": [{\"position\": 7, \"pdo\": \"0x1600\"}, {\"position\": 7, \"pdo\": \"0x1600\"}]}]",
              ""));
}

static const char *ROUTE_TO_1623 =
    ", \"routes\": [{\"from\": {\"position\": 5, \"pdo\": \"0x1A01\"},"
    " \"to\": [{\"position\": 7, \"pdo\": \"0x1623\"}]}]";

void test_outputs_RouteOfEqualSizes_ShouldBeAccepted(void)
{
    TEST_ASSERT_EQUAL_INT(ECAT_CONFIG_OK, parse(ROUTE_TO_1623, ""));
}

void test_outputs_RouteOverAnInterpolatedEntry_ShouldReject(void)
{
    char master[512];
    snprintf(master, sizeof(master), "%s%s", INTERP, ROUTE_TO_1623);
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK, parse(master, AXIS_607A));
}

void test_outputs_RoutesNotAnArray_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK, parse(", \"routes\": {}", ""));
}

void test_outputs_RouteWithoutDestination_ShouldReject(void)
{
    TEST_ASSERT_NOT_EQUAL(ECAT_CONFIG_OK,
        parse(", \"routes\": [{\"from\": {\"position\": 5, \"pdo\": \"0x1A00\"}, \"to\": []}]", ""));
}
