/*
 * adamcore - high-level AdamNet master (6801 replacement)
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Implements the Z80-visible AdamNet master contract:
 *  - PCB (4 bytes at 0xFEC0 after reset): +0 command/status, +1/+2 address
 *    operand, +3 DCB count. Z80 commands 1 (sync Z80), 2 (sync master),
 *    3 (relocate PCB); the master acknowledges with 0x80 | command.
 *    (Contract confirmed by the EOS ROM itself: its sync loop writes 01
 *    and polls for 0x81 at the PCB, pointer variable at 0xFD70.)
 *  - DCBs (21 bytes each, following the PCB): +0 command/status, +1/+2
 *    buffer address, +3/+4 buffer length, +5..8 block number (LE),
 *    +9 device number, +14/15 retry, +16 add code, +17/18 max length,
 *    +19 device type, +20 node type (per ADAM TRM ch. 3 DCB equates).
 *    Z80 device commands: 1 status, 2 soft reset, 3 write, 4 read.
 *  - The master DMAs intrinsic RAM directly, regardless of the Z80's
 *    current bank switching (TRM: "DMA transfers to AdamNet can take
 *    place only in intrinsic RAM").
 *
 * Device routing: keyboard (0x01) is served locally from the host key
 * queue; every other device is forwarded over BoIP to FujiNet when the
 * link is up (M-D), else completed with the timeout status.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "adamnet.h"
#include "boip.h"
#include "machine.h"
#include "net.h"

enum {
    PCB_DEFAULT = 0xFEC0,
    DCB_SIZE = 21,

    CMD_STATUS = 1,
    CMD_SOFT_RESET = 2,
    CMD_WRITE = 3,
    CMD_READ = 4,

    ST_OK = 0x80,
    ST_NAK = 0x8C,
    ST_TIMEOUT = 0x9B
};

static uint8_t *ram(adamnet *an) { return an->mc->ram; }

static uint16_t dcb_base(adamnet *an, int i)
{
    return (uint16_t)(an->pcb_addr + 4 + i * DCB_SIZE);
}

/* ---- local keyboard device (0x01) ----------------------------------------- */

static int key_available(adamnet *an)
{
    return an->mc->keyq_r != an->mc->keyq_w;
}

static uint8_t key_pop(adamnet *an)
{
    adamcore *mc = an->mc;
    uint8_t k = mc->keyq[mc->keyq_r & (KEYQ_LEN - 1)];
    mc->keyq_r++;
    return k;
}

static void keyboard_dispatch(adamnet *an, uint16_t d, uint8_t cmd)
{
    uint8_t *m = ram(an);
    switch (cmd) {
    case CMD_STATUS:
        m[(uint16_t)(d + 17)] = 1; /* max message length = 1 */
        m[(uint16_t)(d + 18)] = 0;
        m[(uint16_t)(d + 19)] = 0; /* character device */
        m[(uint16_t)(d + 20)] = 1;
        m[(uint16_t)(d + 0)] = ST_OK;
        break;
    case CMD_SOFT_RESET:
        an->mc->keyq_r = an->mc->keyq_w;
        m[(uint16_t)(d + 0)] = ST_OK;
        break;
    case CMD_READ: {
        /* Completes with the keys there are, or a NAK when there are
         * none (below). */
        if (key_available(an)) {
            uint16_t buf =
                (uint16_t)(m[(uint16_t)(d + 1)] | (m[(uint16_t)(d + 2)] << 8));
            uint16_t len =
                (uint16_t)(m[(uint16_t)(d + 3)] | (m[(uint16_t)(d + 4)] << 8));
            uint16_t n = 0;
            if (len == 0) len = 1;
            while (n < len && key_available(an))
                m[(uint16_t)(buf + n++)] = key_pop(an);
            m[(uint16_t)(d + 3)] = (uint8_t)n; /* transferred length */
            m[(uint16_t)(d + 4)] = (uint8_t)(n >> 8);
            m[(uint16_t)(d + 0)] = ST_OK;
        } else {
            /* No key: the keyboard NAKs, as boip.c's ST_NAK reports a
             * FujiNet device's. EOS asks again; ADAMLink II waits for this
             * answer (with the read left pending it showed nothing until a
             * key was pressed). */
            m[(uint16_t)(d + 0)] = ST_NAK;
        }
        break;
    }
    case CMD_WRITE: /* keyboard is read-only */
        m[(uint16_t)(d + 0)] = ST_OK;
        break;
    default:
        break;
    }
}

/* ---- block devices on the host (4-8) -------------------------------------- */

static int host_block_node(adamnet *an, uint8_t dev)
{
    return an->blk_ops && dev >= 4 && dev <= 8 &&
           an->blk_ops->status(an->blk_ud, dev) != ADAMCORE_BLOCK_NO_DRIVE;
}

static void block_status_code(adamnet *an, uint16_t d, int code)
{
    uint8_t *m = ram(an);
    /* As FujiNet's: the code in both nibbles, which EOS selects per unit. */
    m[(uint16_t)(d + 20)] = (uint8_t)((code & 0x0F) | ((code & 0x0F) << 4));
}

/* The transfer's length: the DCB's, or a block when it gives none. */
static uint16_t block_len(const uint8_t *m, uint16_t d)
{
    uint16_t len = (uint16_t)(m[(uint16_t)(d + 3)] | (m[(uint16_t)(d + 4)] << 8));
    return (len == 0 || len > ADAMCORE_BLOCK_SIZE) ? ADAMCORE_BLOCK_SIZE : len;
}

static void block_dispatch(adamnet *an, uint16_t d, uint8_t cmd, uint8_t dev)
{
    uint8_t *m = ram(an);
    uint8_t buf[ADAMCORE_BLOCK_SIZE];
    uint32_t blk = (uint32_t)m[(uint16_t)(d + 5)] |
                   ((uint32_t)m[(uint16_t)(d + 6)] << 8) |
                   ((uint32_t)m[(uint16_t)(d + 7)] << 16) |
                   ((uint32_t)m[(uint16_t)(d + 8)] << 24);
    uint16_t addr = (uint16_t)(m[(uint16_t)(d + 1)] | (m[(uint16_t)(d + 2)] << 8));
    uint16_t len, i;
    int code;

    switch (cmd) {
    case CMD_STATUS:
        code = an->blk_ops->status(an->blk_ud, dev);
        m[(uint16_t)(d + 17)] = (uint8_t)(ADAMCORE_BLOCK_SIZE & 0xFF);
        m[(uint16_t)(d + 18)] = (uint8_t)(ADAMCORE_BLOCK_SIZE >> 8);
        m[(uint16_t)(d + 19)] = 1; /* a block device */
        block_status_code(an, d, code);
        m[(uint16_t)(d + 0)] = ST_OK;
        break;
    case CMD_SOFT_RESET:
        an->blk_staged[dev] = 0;
        m[(uint16_t)(d + 0)] = ST_OK;
        break;
    case CMD_READ:
        /* A drive answers the first read of a block it isn't on with
         * "busy", and the guest asks again (boip.c's block_read_busy()). */
        if (!an->blk_staged[dev] || an->blk_block[dev] != blk) {
            an->blk_staged[dev] = 1;
            an->blk_block[dev] = blk;
            m[(uint16_t)(d + 0)] = ST_TIMEOUT;
            break;
        }
        code = an->blk_ops->read(an->blk_ud, dev, blk, buf);
        block_status_code(an, d, code);
        if (code != ADAMCORE_BLOCK_OK) {
            m[(uint16_t)(d + 0)] = ST_TIMEOUT;
            break;
        }
        len = block_len(m, d);
        for (i = 0; i < len; i++) /* DMA wraps at 64K */
            m[(uint16_t)(addr + i)] = buf[i];
        m[(uint16_t)(d + 3)] = (uint8_t)len;
        m[(uint16_t)(d + 4)] = (uint8_t)(len >> 8);
        m[(uint16_t)(d + 0)] = ST_OK;
        break;
    case CMD_WRITE:
        an->blk_staged[dev] = 0;
        len = block_len(m, d);
        memset(buf, 0, sizeof buf);
        for (i = 0; i < len; i++)
            buf[i] = m[(uint16_t)(addr + i)];
        code = an->blk_ops->write(an->blk_ud, dev, blk, buf);
        block_status_code(an, d, code);
        m[(uint16_t)(d + 0)] = code == ADAMCORE_BLOCK_OK ? ST_OK : ST_TIMEOUT;
        break;
    default:
        break;
    }
}

void adamcore_set_block_ops(adamcore *c, const adamcore_block_ops *ops,
                            void *ud)
{
    c->an.blk_ops = ops;
    c->an.blk_ud = ud;
    memset(c->an.blk_staged, 0, sizeof c->an.blk_staged);
}

/* ---- master scan ----------------------------------------------------------- */

void adamnet_init(adamnet *an, struct adamcore *mc)
{
    memset(an, 0, sizeof(*an));
    an->mc = mc;
    an->pcb_addr = PCB_DEFAULT;
    if (mc->cfg.boip_listen_port > 0)
        an->link = boip_create(mc->cfg.boip_listen_addr,
                              mc->cfg.boip_listen_port);
}

void adamnet_reset(adamnet *an)
{
    an->active = 1;
    an->pcb_addr = PCB_DEFAULT;
    if (an->link)
        boip_bus_reset(an->link);
}

void adamnet_shutdown(adamnet *an)
{
    if (an->link) {
        boip_destroy(an->link);
        an->link = 0;
    }
}

/* ---- public BoIP link queries ---------------------------------------------- */

void adamcore_set_boip_trace(adamcore *c, adamcore_boip_trace_fn fn, void *ud)
{
    if (c->an.link)
        boip_set_trace(c->an.link, fn, ud);
}

int adamcore_boip_connected(const adamcore *c)
{
    return c->an.link ? boip_connected(c->an.link) : 0;
}

/* Cached: adamnet_scan runs per scanline, so a getenv() per DCB here is
 * ~15k calls a second. */
static int an_trace(void)
{
    static int t = -1;
    if (t < 0) t = getenv("ADAMCORE_AN_TRACE") != NULL;
    return t;
}

void adamnet_scan(adamnet *an)
{
    uint8_t *m;
    uint8_t cmd;
    int i, ndev;

    if (!an->active) return;
    m = ram(an);

    if (an->link) {
        boip_poll(an->link);
        /* EOS's boot-device scan usually finishes before FujiNet's
         * client manages to connect; reboot once so the scan sees it. */
        if (boip_take_first_connect(an->link) &&
            an->mc->cfg.start_machine == ADAMCORE_MACHINE_ADAM)
            adamcore_request_reset(an->mc, 0);
    }

    /* PCB commands */
    cmd = m[an->pcb_addr];
    switch (cmd) {
    case 1: /* synchronize Z80 */
        m[an->pcb_addr] = 0x81;
        return;
    case 2: /* synchronize master */
        m[an->pcb_addr] = 0x82;
        return;
    case 3: { /* relocate PCB (EOS moves the whole structure itself) */
        uint16_t na = (uint16_t)(m[(uint16_t)(an->pcb_addr + 1)] |
                                 (m[(uint16_t)(an->pcb_addr + 2)] << 8));
        m[an->pcb_addr] = 0x83;
        an->pcb_addr = na;
        return;
    }
    default:
        break;
    }

    /* DCB commands. The DCB table is owned by EOS: PCB+3 holds the
     * count EOS maintains, and each DCB names its target AdamNet node
     * in the ADDRESS CODE field at +16 (this is how the EOS roll-call
     * probes addresses 1..15 through a single DCB). */
    ndev = m[(uint16_t)(an->pcb_addr + 3)];
    if (ndev > 32) ndev = 32;
    for (i = 0; i < ndev; i++) {
        uint16_t d = dcb_base(an, i);
        uint8_t dcmd = m[(uint16_t)(d + 0)];
        uint8_t dev = (uint8_t)(m[(uint16_t)(d + 16)] & 0x0F);

        if (dcmd < CMD_STATUS || dcmd > CMD_READ)
            continue;

        if (an_trace()) {
            static uint32_t last_tag;
            uint32_t tag = ((uint32_t)d << 8) | (dev << 4) | dcmd |
                           ((uint32_t)m[(uint16_t)(d + 5)] << 16);
            if (tag != last_tag) {
                fprintf(stderr,
                        "[%8llu] AN: dcb=%04X dev=%X cmd=%d len=%u blk=%u "
                        "buf=%04X\n",
                        (unsigned long long)net_now_ms(), d, dev, dcmd,
                        m[(uint16_t)(d + 3)] | (m[(uint16_t)(d + 4)] << 8),
                        m[(uint16_t)(d + 5)] | (m[(uint16_t)(d + 6)] << 8),
                        m[(uint16_t)(d + 1)] | (m[(uint16_t)(d + 2)] << 8));
                last_tag = tag;
            }
        }

        if (dev == 0x01) {
            keyboard_dispatch(an, d, dcmd);
        } else if (host_block_node(an, dev)) {
            block_dispatch(an, d, dcmd, dev);
        } else if (an->link && boip_connected(an->link)) {
            boip_dispatch(an->link, an->mc, d, dcmd, dev);
        } else {
            m[(uint16_t)(d + 0)] = ST_TIMEOUT;
        }
    }
}
