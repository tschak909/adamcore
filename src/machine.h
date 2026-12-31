/*
 * adamcore - machine glue (memory switcher, I/O decode, frame loop)
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ADAMCORE_MACHINE_H
#define ADAMCORE_MACHINE_H

#include "adamcore.h"
#include "adamnet.h"
#include "eveclock.h"
#include "ide.h"
#include "psg.h"
#include "sn76489.h"
#include "tms9928a.h"
#include "usart2651.h"
#include "adamlink.h"
#include "z80.h"

#define ADAM_CPU_CLOCK   3579545
#define ADAM_LINE_TSTATES 228
#define ADAM_FRAME_LINES  262
#define ADAM_BORDER_TOP   10

#define KEYQ_LEN 256 /* power of two */

struct adamcore {
    z80 cpu;
    tms9928a vdp;
    psg snd;
    adamnet an;
    eveclock clock; /* ports $48-$4B */
    adamcore_printer_fn parallel; /* the parallel printer card: port $40 */
    void *parallel_ud;
    uint8_t synth_fitted;
    sp0256 synth; /* the ADAM Speech Synthesizer: ports $43-$45 */
    ide hd; /* ports $01-$07 and $58-$5B */
    usart2651 serial[4]; /* ports $44-$47, $4C-$4F, $54-$57 and $5C-$5F */
    adamlink modem; /* ports $5E and $5F */
    int speech_volume; /* per cent */

    adamcore_config cfg;

    uint8_t ram[0x10000];  /* 64K intrinsic */

    /* The memory expander: xram_banks of 64K, and the one port $42 picked
     * (NULL past the last). A 64K card isn't wired to the port's decoder, so
     * its one bank is always there. */
    uint8_t *xram;
    int xram_banks;
    uint8_t *xram_bank;

    uint8_t os7[0x2000];
    uint8_t eos[0x2000];
    uint8_t wp[0x8000];
    uint8_t cart[0x8000];
    int cart_size;
    uint8_t xrom[0x8000]; /* the expansion ROM, $FF without one */

    /* Optional cartridge device owning the $8000-$FFFF window; when set it
     * supersedes cart[] entirely. See adamcore_cart_ops. */
    const adamcore_cart_ops *cart_ops;
    void *cart_ops_ud;

    /* Optional video chip of the host's, in vdp's place. */
    const adamcore_video_ops *video_ops;
    void *video_ops_ud;
    uint8_t video_int; /* its interrupt pin, as last seen */

    uint8_t cv;       /* created as a ColecoVision (cfg.start_machine) */

    /* Super Game Module, meaningful only when cfg.sgm; the two memory
     * switches only when cv as well (an ADAM has its own). Both clear at
     * power-on and on a console reset: the SGM hangs off the expansion
     * connector, which unlike the cartridge edge does carry /RESET. */
    uint8_t sgm_ram_en;   /* port $53 bit 0: 24K RAM over $2000-$7FFF */
    uint8_t sgm_bios_off; /* port $7F bit 1 clear: RAM over the BIOS   */
    uint8_t ay_addr;      /* port $50: the AY's latched register number */
    uint8_t ay_regs[AY_NREG]; /* emu-thread mirror; what port $52 reads  */

    uint8_t mem_ctrl; /* port 0x7F: D0-D1 lower bank, D2-D3 upper bank */
    uint8_t net_ctrl; /* port 0x3F: bit0 net reset, bit1 EOS ROM enable */
    int game_mode;    /* 1 after a mode-1 (ColecoVision) reset */

    uint16_t palette_rgb[16];
    uint16_t fb[ADAMCORE_FB_WIDTH * ADAMCORE_FB_HEIGHT];
    uint16_t fb_prev[ADAMCORE_FB_WIDTH * ADAMCORE_FB_HEIGHT];

    /* input, written from other threads */
    volatile uint16_t joy[2];
    volatile int pending_reset; /* -1 none, 0 ADAM, 1 CV */
    uint8_t keyq[KEYQ_LEN];
    volatile uint32_t keyq_w, keyq_r;
    uint8_t joy_mode; /* strobe state: 0 keypad, 1 joystick */

    /* The controller ports' spinners (see spin_step in machine.c). */
    struct {
        volatile uint32_t turned; /* all its steps so far; the host's */
        uint32_t seen;            /* those the machine has taken over */
        int todo;                 /* steps in this frame */
        uint8_t up;               /* which way they go */
        uint8_t low;              /* a step, until the port is read */
        uint8_t taken;            /* the Z80 took its interrupt */
        uint8_t age;              /* in frames */
    } spin[2];

    uint64_t frame_start_cycles;
    unsigned long nmi_count;

    /* Debugger support (adamcore_debug.h). A frame in progress under
     * adamcore_debug_run keeps its cursor here so run_frame and debug_run
     * can hand execution back and forth without losing a cycle. Zero cost
     * when the debugger is unused: run_frame only tests dbg_in_frame. */
    int dbg_in_frame;         /* 1 = partial frame outstanding */
    int dbg_line;             /* current scanline 0..261 */
    uint64_t dbg_line_target; /* cycle target ending the current line */
    uint8_t bp_map[0x2000];   /* 64K PC bitmap */
    int bp_count;
    int (*exec_hook)(void *ud, struct adamcore *c, uint16_t pc);
    void *exec_hook_ud;
    uint64_t frame_count;     /* completed frames, either run path */

    /* adamcore_set_bus_hook: while a hook is installed cpu.mem_read & co.
     * point at wrappers and the real handlers wait here. */
    void (*bus_hook)(void *ud, int kind, uint16_t addr, uint8_t val);
    void *bus_hook_ud;
    uint8_t (*bus_mem_read)(void *ud, uint16_t a);
    void (*bus_mem_write)(void *ud, uint16_t a, uint8_t v);
    uint8_t (*bus_io_read)(void *ud, uint16_t p);
    void (*bus_io_write)(void *ud, uint16_t p, uint8_t v);

    /* Emulation-thread mirror of the SN76489 registers, updated in io_write
     * with the same sn_write_reg the audio thread applies later. The live
     * chip (snd.sn) belongs to the audio thread and runs ~50 ms behind;
     * adamcore_psg_sn_state reads only this copy. */
    sn76489 sn_mirror;

    /* adamcore_vdp_line_capture_enable: the VDP registers and status as each
     * line finished, stamped with frame_count + 1 (0 = never captured). */
    int line_cap_en;
    uint8_t line_cap_regs[ADAM_FRAME_LINES][8];
    uint8_t line_cap_status[ADAM_FRAME_LINES];
    uint64_t line_cap_stamp[ADAM_FRAME_LINES];
};

/* Internal helpers shared between machine.c's frame loop and debug.c's
 * instruction-stepped equivalent. Both must produce bit-identical machine
 * state; keeping the pieces in one place is what guarantees it. */
void machine_apply_pending_reset(adamcore *c);
void machine_line_begin(adamcore *c, int line); /* the VBlank NMI */
void machine_line_end(adamcore *c, int line);  /* render + adamnet scan */
int  machine_frame_tail(adamcore *c);          /* psg publish, borders, diff */
uint8_t machine_mem_read(adamcore *c, uint16_t a);  /* side-effect free */
void machine_mem_write(adamcore *c, uint16_t a, uint8_t v);

#endif
