// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Autonomy®

#include "routes.h"

#include <ctype.h>
#include <stddef.h>
#include <string.h>

void ecat_routes_copy(const ecat_route_rt_t *routes, int count, const uint8_t *in, uint8_t *out)
{
    /* Offsets and lengths were checked against the regions when the routes were resolved. */
    for (int i = 0; i < count; i++)
        memcpy(out + routes[i].out_byte, in + routes[i].in_byte, routes[i].len);
}

int64_t ecat_index_value(const char *s)
{
    if (s == NULL || !((s[0] == '0' || s[0] == '#') && (s[1] == 'x' || s[1] == 'X')))
        return -1;
    const char *d = s + 2;
    size_t n = strlen(d);
    if (n == 0 || n > 8)
        return -1;
    int64_t v = 0;
    for (size_t i = 0; i < n; i++) {
        int c = tolower((unsigned char)d[i]);
        if (!isxdigit(c))
            return -1;
        v = v * 16 + (c <= '9' ? c - '0' : c - 'a' + 10);
    }
    return v;
}

uint32_t ecat_pdo_bits(const ecat_pdo_t *pdo)
{
    uint32_t bits = 0;
    for (int i = 0; i < pdo->entry_count; i++)
        bits += pdo->entries[i].bit_length;
    return bits;
}

const ecat_pdo_t *ecat_slave_find_pdo(const ecat_slave_t *slave, uint32_t pdo_index, bool output)
{
    const ecat_pdo_t *pdos = output ? slave->rx_pdos : slave->tx_pdos;
    int count = output ? slave->rx_pdo_count : slave->tx_pdo_count;
    for (int i = 0; i < count; i++) {
        if (ecat_index_value(pdos[i].index) == (int64_t)pdo_index)
            return &pdos[i];
    }
    return NULL;
}

static bool is_padding(const ecat_pdo_entry_t *e)
{
    return ecat_index_value(e->index) == 0;
}

/* The layout entry of PDO @p pdo_index whose configured entry is @p e. */
static const ecat_layout_entry_t *layout_entry_of(const ecat_layout_t *layout, int position,
                                                  uint32_t pdo_index, const ecat_pdo_entry_t *e,
                                                  bool output)
{
    int64_t index = ecat_index_value(e->index);
    for (int i = 0; i < layout->entry_count; i++) {
        const ecat_layout_entry_t *l = &layout->entries[i];
        if (l->slave_position == position && l->is_output == output &&
            ecat_index_value(l->pdo_index) == (int64_t)pdo_index &&
            ecat_index_value(l->entry_index) == index && l->entry_subindex == e->subindex)
            return l;
    }
    return NULL;
}

int ecat_pdo_range(const ecat_slave_t *slave, const ecat_layout_t *layout, uint32_t pdo_index,
                   bool output, uint32_t *byte_off, uint32_t *bytes)
{
    const ecat_pdo_t *pdo = ecat_slave_find_pdo(slave, pdo_index, output);
    if (pdo == NULL)
        return -1;

    /* The first non-padding entry places the PDO; the padding before it shifts the start back. */
    uint32_t lead_bits = 0;
    const ecat_layout_entry_t *first = NULL;
    for (int i = 0; i < pdo->entry_count && first == NULL; i++) {
        if (is_padding(&pdo->entries[i])) {
            lead_bits += pdo->entries[i].bit_length;
            continue;
        }
        first = layout_entry_of(layout, slave->position, pdo_index, &pdo->entries[i], output);
        if (first == NULL)
            return -1;
    }
    if (first == NULL || first->bit_offset < lead_bits)
        return -1;

    uint32_t start = first->bit_offset - lead_bits;
    uint32_t bits = ecat_pdo_bits(pdo);
    uint32_t region_bits = (output ? layout->output_bytes : layout->input_bytes) * 8u;
    if (start % 8u != 0 || bits % 8u != 0 || bits == 0 || start + bits > region_bits)
        return -1;
    *byte_off = start / 8u;
    *bytes = bits / 8u;
    return 0;
}

const ecat_layout_entry_t *ecat_layout_find(const ecat_layout_t *layout, int position,
                                            uint32_t index, uint8_t subindex, bool output)
{
    for (int i = 0; i < layout->entry_count; i++) {
        const ecat_layout_entry_t *l = &layout->entries[i];
        if (l->slave_position == position && l->is_output == output &&
            ecat_index_value(l->entry_index) == (int64_t)index && l->entry_subindex == subindex)
            return l;
    }
    return NULL;
}
