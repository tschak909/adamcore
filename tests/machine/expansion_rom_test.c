/*
 * expansion_rom_test: the ROM in the ADAM's second slot.
 *
 * Through the Z80's own bus handlers: an empty socket, ROMs of each size, writes
 * (which must not reach a cartridge device), the other upper halves of the memory
 * map, a reset, and a ColecoVision, which has no such slot.
 *
 * Needs no ROMs and never skips.
 *
 * Contributed from BMAdam (https://github.com/jhonnaker1/bmadam).
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <string.h>

#include "adamcore.h"
#include "adamcore_debug.h"
#include "machine.h"

static int failures;
static uint8_t os7[ADAMCORE_OS7_ROM_SIZE], eos[ADAMCORE_EOS_ROM_SIZE],
    wp[ADAMCORE_WP_ROM_SIZE], rom[0x8001];

static void check(const char *what, int ok)
{
    printf("%-60s %s\n", what, ok ? "ok" : "FAIL");
    if (!ok) failures++;
}

static adamcore *create(adamcore_machine machine)
{
    adamcore_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.os7_rom_data = os7;
    cfg.eos_rom_data = eos;
    cfg.wp_rom_data = wp;
    cfg.start_machine = machine;
    return adamcore_create(&cfg);
}

#define OUT(p, v) c->cpu.io_write(c, (p), (uint8_t)(v))
#define RD(a)     c->cpu.mem_read(c, (uint16_t)(a))
#define WR(a, v)  c->cpu.mem_write(c, (uint16_t)(a), (uint8_t)(v))

/* The whole upper half is the ROM, size bytes over and over, or $FF for 0. */
static int holds(adamcore *c, unsigned size)
{
    unsigned i;
    for (i = 0; i < 0x8000; i++)
        if (RD(0x8000 + i) != (size ? rom[i % size] : 0xFF))
            return 0;
    return 1;
}

static int device_writes;
static uint8_t device_read(void *ud, uint16_t off, int commit)
{
    (void)ud; (void)off; (void)commit;
    return 0xC5;
}
static void device_write(void *ud, uint16_t off, uint8_t v)
{
    (void)ud; (void)off; (void)v;
    device_writes++;
}

int main(void)
{
    static const adamcore_cart_ops device = { device_read, device_write, NULL };
    static const unsigned sizes[] = { 0x1000, 0x2000, 0x4000, 0x8000 };
    unsigned i;
    char name[80];
    adamcore *c = create(ADAMCORE_MACHINE_ADAM);
    if (!c) {
        check("created", 0);
        return 1;
    }
    for (i = 0; i < sizeof rom; i++)
        rom[i] = (uint8_t)(i * 7 + (i >> 8) * 13);

    OUT(0x7F, 0x05); /* expansion ROM above, the ADAM's memory below */
    check("an empty socket reads FF", holds(c, 0));
    for (i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        snprintf(name, sizeof name, "%uK", sizes[i] / 1024);
        check(name, adamcore_set_expansion_rom(c, rom, sizes[i]) == (int)sizes[i] &&
                        holds(c, sizes[i]));
    }
    check("over 32K is refused, and changes nothing",
          adamcore_set_expansion_rom(c, rom, 0x8001) == -1 && holds(c, 0x8000));
    check("a debugger sees it too", adamcore_peek(c, 0x8123) == rom[0x123]);

    adamcore_set_cart_ops(c, &device, NULL);
    WR(0x8000, 0x12);
    WR(0xFFFF, 0x12);
    check("it is a ROM", holds(c, 0x8000));
    check("writes don't reach the cartridge", device_writes == 0);
    OUT(0x7F, 0x0D);
    WR(0x8000, 0x12);
    check("the cartridge is where it was", RD(0x8000) == 0xC5 && device_writes == 1);
    OUT(0x7F, 0x01);
    WR(0x8000, 0x34);
    check("and the ADAM's memory", RD(0x8000) == 0x34);

    adamcore_request_reset(c, 0);
    machine_apply_pending_reset(c);
    OUT(0x7F, 0x05);
    check("a reset leaves it in", holds(c, 0x8000));
    check("taken out", adamcore_set_expansion_rom(c, NULL, 0) == 0 && holds(c, 0));
    adamcore_destroy(c);

    c = create(ADAMCORE_MACHINE_CV);
    check("a ColecoVision has none",
          c && adamcore_set_expansion_rom(c, rom, 0x8000) == -1);
    if (c) adamcore_destroy(c);
    return failures != 0;
}
