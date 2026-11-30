/*
 * block_ops_test: AdamNet block devices served by the host
 * (adamcore_set_block_ops), with no BoIP link.
 *
 * Drives the master's DCB interface directly, as boip_fake_fujinet does: a
 * one-entry DCB table at the default PCB, posted the way EOS posts it. The
 * host serves an 8-block image as node 4, an empty drive as node 5, and
 * declines everything else (which then completes with the timeout status,
 * as an empty AdamNet address does).
 *
 * Needs no ROMs and never skips.
 *
 * Contributed from BMAdam (https://github.com/jhonnaker1/bmadam).
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <string.h>

#include "adamcore.h"
#include "machine.h"

#define PCB 0xFEC0
#define BLOCKS 8

static adamcore *C;
static uint16_t dcb0;
static uint8_t image[BLOCKS][ADAMCORE_BLOCK_SIZE];
static int reads, writes;
static int failures;

static int op_status(void *ud, int node)
{
    (void)ud;
    if (node == 4) return ADAMCORE_BLOCK_OK;
    if (node == 5) return ADAMCORE_BLOCK_NO_MEDIA;
    return ADAMCORE_BLOCK_NO_DRIVE;
}

static int op_read(void *ud, int node, uint32_t block, uint8_t *buf)
{
    (void)ud;
    if (node != 4) return ADAMCORE_BLOCK_NO_MEDIA;
    if (block >= BLOCKS) return ADAMCORE_BLOCK_NO_BLOCK;
    memcpy(buf, image[block], ADAMCORE_BLOCK_SIZE);
    reads++;
    return ADAMCORE_BLOCK_OK;
}

static int op_write(void *ud, int node, uint32_t block, const uint8_t *buf)
{
    (void)ud;
    if (node != 4) return ADAMCORE_BLOCK_NO_MEDIA;
    if (block >= BLOCKS) return ADAMCORE_BLOCK_NO_BLOCK;
    memcpy(image[block], buf, ADAMCORE_BLOCK_SIZE);
    writes++;
    return ADAMCORE_BLOCK_OK;
}

static const adamcore_block_ops ops = { op_status, op_read, op_write };

static void check(const char *name, int ok)
{
    printf("%-52s %s\n", name, ok ? "ok" : "FAIL");
    if (!ok) failures++;
}

static void post_dcb(uint8_t dev, uint8_t cmd, uint16_t buf, uint16_t len,
                     uint32_t blk)
{
    uint8_t *m = C->ram;
    memset(&m[dcb0], 0, 21);
    m[dcb0 + 1] = (uint8_t)buf;
    m[dcb0 + 2] = (uint8_t)(buf >> 8);
    m[dcb0 + 3] = (uint8_t)len;
    m[dcb0 + 4] = (uint8_t)(len >> 8);
    m[dcb0 + 5] = (uint8_t)blk;
    m[dcb0 + 6] = (uint8_t)(blk >> 8);
    m[dcb0 + 7] = (uint8_t)(blk >> 16);
    m[dcb0 + 8] = (uint8_t)(blk >> 24);
    m[dcb0 + 16] = dev;
    m[dcb0 + 0] = cmd;
}

/* The host's devices answer inside the scan, so a frame is plenty. */
static uint8_t run_dcb(void)
{
    adamcore_run_frame(C);
    return C->ram[dcb0];
}

int main(void)
{
    adamcore_config cfg;
    static uint8_t os7[ADAMCORE_OS7_ROM_SIZE];
    uint8_t *m;
    uint8_t st;
    int i, j, same;

    for (i = 0; i < BLOCKS; i++)
        for (j = 0; j < ADAMCORE_BLOCK_SIZE; j++)
            image[i][j] = (uint8_t)(i * 37 + j * 11 + (j >> 5));

    memset(&cfg, 0, sizeof cfg);
    cfg.start_machine = ADAMCORE_MACHINE_CV; /* no EOS roll call */
    cfg.os7_rom_data = os7;
    cfg.audio_rate = 44100;
    C = adamcore_create(&cfg);
    if (!C) { fprintf(stderr, "create failed\n"); return 2; }
    adamcore_set_block_ops(C, &ops, NULL);
    m = C->ram;

    /* enable the master without EOS: a one-entry DCB table */
    C->an.active = 1;
    m[PCB] = 0;
    m[PCB + 3] = 1;
    dcb0 = PCB + 4;

    /* STATUS */
    post_dcb(4, 1, 0, 0, 0);
    st = run_dcb();
    check("STATUS node 4 completes 0x80", st == 0x80);
    check("  max length 1024", m[dcb0 + 17] == 0x00 && m[dcb0 + 18] == 0x04);
    check("  block device type", m[dcb0 + 19] == 1);
    check("  status nibbles 0 (ready)", m[dcb0 + 20] == 0x00);

    post_dcb(5, 1, 0, 0, 0);
    st = run_dcb();
    check("STATUS of an empty drive completes 0x80", st == 0x80);
    check("  with the no-media code in both nibbles", m[dcb0 + 20] == 0x33);

    post_dcb(6, 1, 0, 0, 0);
    st = run_dcb();
    check("a node the host declines times out (0x9B)", st == 0x9B);

    /* READ: busy first, as boip.c's block_read_busy, then the data */
    post_dcb(4, 4, 0x4000, 1024, 2);
    st = run_dcb();
    check("first READ of a block answers busy (0x9B)", st == 0x9B);
    check("  and reads nothing yet", reads == 0);
    post_dcb(4, 4, 0x4000, 1024, 2);
    st = run_dcb();
    check("second READ completes 0x80", st == 0x80);
    same = memcmp(&m[0x4000], image[2], 1024) == 0;
    check("  block 2 DMAed to the buffer", same);
    check("  transferred length 1024",
          m[dcb0 + 3] == 0x00 && m[dcb0 + 4] == 0x04);

    post_dcb(4, 4, 0x4000, 1024, BLOCKS);
    run_dcb();
    post_dcb(4, 4, 0x4000, 1024, BLOCKS);
    st = run_dcb();
    check("READ past the end fails (0x9B)", st == 0x9B);
    check("  with the no-block code", m[dcb0 + 20] == 0x22);

    /* WRITE: straight through, and it moves the head off the block */
    for (j = 0; j < 1024; j++)
        m[0x4400 + j] = (uint8_t)(0xFF - j);
    post_dcb(4, 3, 0x4400, 1024, 3);
    st = run_dcb();
    check("WRITE completes 0x80", st == 0x80);
    check("  the block is written",
          writes == 1 && image[3][0] == 0xFF && image[3][1023] == 0x00);

    /* A DMA that runs past 0xFFFF wraps to 0x0000, as boip.c's does. */
    post_dcb(4, 4, 0xFF00, 1024, 1);
    run_dcb();
    post_dcb(4, 4, 0xFF00, 1024, 1);
    {
        uint8_t keep[0x300];
        memcpy(keep, &m[0], sizeof keep);
        st = run_dcb();
        check("READ into the top of RAM wraps at 64K",
              st == 0x80 && m[0x0000] == image[1][0x100]);
        memcpy(&m[0], keep, sizeof keep);
    }

    /* Uninstalled: back to no devices */
    adamcore_set_block_ops(C, NULL, NULL);
    post_dcb(4, 1, 0, 0, 0);
    st = run_dcb();
    check("with the ops removed node 4 times out", st == 0x9B);

    adamcore_destroy(C);
    if (failures) {
        fprintf(stderr, "\nblock_ops_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("\nblock_ops_test: PASS\n");
    return 0;
}
