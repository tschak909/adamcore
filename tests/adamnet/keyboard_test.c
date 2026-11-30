/*
 * keyboard_test: the AdamNet keyboard (node 1) as the master serves it.
 *
 * A READ with keys queued completes 0x80 with them; with none it completes
 * with a NAK (0x8C) instead of staying pending, as an empty keyboard
 * answers. EOS asks again either way; Coleco's ADAMLink II waits for that
 * answer before it draws its screen.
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

static adamcore *C;
static uint16_t dcb0;
static int failures;

static void check(const char *name, int ok)
{
    printf("%-48s %s\n", name, ok ? "ok" : "FAIL");
    if (!ok) failures++;
}

static void post_read(uint16_t buf, uint16_t len)
{
    uint8_t *m = C->ram;
    memset(&m[dcb0], 0, 21);
    m[dcb0 + 1] = (uint8_t)buf;
    m[dcb0 + 2] = (uint8_t)(buf >> 8);
    m[dcb0 + 3] = (uint8_t)len;
    m[dcb0 + 4] = (uint8_t)(len >> 8);
    m[dcb0 + 16] = 1;   /* the keyboard */
    m[dcb0 + 0] = 4;    /* READ */
}

int main(void)
{
    adamcore_config cfg;
    static uint8_t os7[ADAMCORE_OS7_ROM_SIZE];
    uint8_t *m;

    memset(&cfg, 0, sizeof cfg);
    cfg.start_machine = ADAMCORE_MACHINE_CV; /* no EOS roll call */
    cfg.os7_rom_data = os7;
    cfg.audio_rate = 44100;
    C = adamcore_create(&cfg);
    if (!C) { fprintf(stderr, "create failed\n"); return 2; }
    m = C->ram;
    C->an.active = 1;
    m[PCB] = 0;
    m[PCB + 3] = 1;
    dcb0 = PCB + 4;

    post_read(0x4000, 1);
    adamcore_run_frame(C);
    check("READ with no key completes with a NAK (0x8C)", m[dcb0] == 0x8C);

    adamcore_inject_key(C, 'A');
    post_read(0x4000, 1);
    adamcore_run_frame(C);
    check("READ with a key queued completes 0x80", m[dcb0] == 0x80);
    check("  and delivers it", m[0x4000] == 'A');
    check("  transferred length 1", m[dcb0 + 3] == 1 && m[dcb0 + 4] == 0);

    post_read(0x4000, 1);
    adamcore_run_frame(C);
    check("the queue empty again: NAK", m[dcb0] == 0x8C);

    adamcore_destroy(C);
    if (failures) {
        fprintf(stderr, "\nkeyboard_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("\nkeyboard_test: PASS\n");
    return 0;
}
