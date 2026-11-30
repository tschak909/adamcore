/*
 * adamcore - high-level AdamNet master (PCB/DCB) with BoIP forwarding
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * References: Coleco ADAM Technical Reference Manual ch. 3 (AdamNet,
 * DCB/PCB structures, port 3FH semantics) and the author's own
 * "All About AdamNet" protocol reference / fujinet-pc ADAM sources
 * for the wire behavior forwarded over BoIP.
 */
#ifndef ADAMCORE_ADAMNET_H
#define ADAMCORE_ADAMNET_H

#include <stdint.h>

#include "adamcore.h"

struct adamcore;

typedef struct adamnet {
    struct adamcore *mc;
    uint16_t pcb_addr;
    int active; /* master running (post net-reset) */

    /* local keyboard device buffer is the core key queue in adamcore */

    /* BoIP link state lives in boip.c */
    struct boip *link;

    /* Block devices the host serves (adamcore_set_block_ops), and the block
     * each one's head is on (see block_read_busy() in boip.c). */
    const adamcore_block_ops *blk_ops;
    void *blk_ud;
    uint8_t blk_staged[16];
    uint32_t blk_block[16];
} adamnet;

void adamnet_init(adamnet *an, struct adamcore *mc);
void adamnet_reset(adamnet *an);        /* port 3F bit0 hardware reset */
void adamnet_scan(adamnet *an);         /* called once per scanline */
void adamnet_shutdown(adamnet *an);

#endif
