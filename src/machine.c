/*
 * adamcore - machine glue: ADAM/CV memory switcher, I/O decode, frame loop,
 * and the public library API.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * Hardware model from the Coleco ADAM Technical Reference Manual:
 *  - Port 7FH memory map control: D0-D1 lower 32K (00 SmartWriter/EOS ROM,
 *    01 intrinsic RAM, 10 expansion RAM, 11 OS7 + 24K intrinsic RAM),
 *    D2-D3 upper 32K (00 intrinsic RAM, 01 expansion ROM, 10 expansion
 *    RAM, 11 cartridge).
 *  - Port 3FH: bit0 AdamNet reset (set-then-clear), bit1 EOS ROM enable
 *    (overlays the 8K EOS ROM on the top of the SmartWriter window).
 *  - Ports 80H-FFH: ColecoVision-compatible I/O (controllers, VDP, PSG).
 *  - Computer reset selects SmartWriter + intrinsic RAM; game reset
 *    selects OS7 + 24K RAM low and cartridge high.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "adamcore_debug.h"
#include "cart.h"
#include "machine.h"
#include "palette.h"

/* ---- memory -------------------------------------------------------------- */

/* The bus read, with `commit` telling a device whether this is a real cycle.
 *
 * commit = 1 is the Z80 executing: a cartridge device may move a bank or fire
 * a hotspot. commit = 0 is machine_mem_read() below -- adamcore_peek,
 * adamcore_peek_block, and through them every debugger memory view and
 * disassembly line -- where the byte must come back with nothing observable
 * changed. MAME calls the same distinction side_effects_disabled().
 *
 * This matters more than it looks. A FujiNet cartridge decodes a read-hotspot
 * mailbox in the top three pages of its window, so a debugger that peeked
 * through the committing path would arm protocol registers, append bytes to
 * the outgoing stream, and eventually hit the ROM-swap hotspot -- merely
 * opening a memory view would corrupt the link. Everything below 0x8000 is a
 * plain banked-array decode and ignores the flag. */
static uint8_t mem_read_at(adamcore *c, uint16_t a, int commit)
{
    if (a < 0x8000) {
        switch (c->mem_ctrl & 3) {
        case 0:
            if ((c->net_ctrl & 2) && a >= 0x6000)
                return c->eos[a - 0x6000];
            return c->wp[a];
        case 1: return c->ram[a];
        case 2: return c->xram[a];
        default:
            /* OS7 low, RAM above -- but how much RAM depends on the machine.
             *
             * An ADAM in game mode has its own 64K behind this map, so the
             * whole 24K is real. A ColecoVision does NOT: it has 1K, at
             * $6000-$63FF, mirrored up through $7FFF by partial decoding,
             * with $2000-$5FFF unpopulated. Serving a bare console 24K here
             * would be modelling an Opcode Super Game Module that is not
             * plugged in.
             *
             * The mirror is not cosmetic. A FujiNet cartridge relies on it:
             * A15 does not reach the cartridge connector, so a RAM access at
             * $7C00-$7FFF puts exactly the same bits on A0-A14 as a cartridge
             * read of $FC00-$FFFF, which is why the cartridge firmware serves
             * speculatively and commits only on the chip select. It is also
             * why the network-boot swap stub is safe to run from $6000. */
            if (a < 0x2000)
                return (c->cv && c->sgm_bios_off) ? c->ram[a] : c->os7[a];
            if (!c->cv || c->sgm_ram_en)
                return c->ram[a];
            if (a >= 0x6000)
                return c->ram[0x6000 | (a & 0x03FF)];
            return 0xFF; /* unpopulated */
        }
    }
    switch ((c->mem_ctrl >> 2) & 3) {
    case 0: return c->ram[a];
    case 1: return 0xFF; /* expansion ROM socket, unpopulated */
    case 2: return c->xram[a];
    default:
        if (c->cart_ops)
            return c->cart_ops->read(c->cart_ops_ud, (uint16_t)(a - 0x8000),
                                     commit);
        return c->cart_size > 0 ? c->cart[a - 0x8000] : 0xFF;
    }
}

static uint8_t mem_read(void *ud, uint16_t a)
{
    return mem_read_at((adamcore *)ud, a, 1);
}

/* The bus write. `commit` carries the same meaning as in mem_read_at: 1 is
 * the Z80, 0 is machine_mem_write() (adamcore_poke). Only the cartridge
 * window looks at it -- a debugger memory edit must not switch a bank. */
static void mem_write_at(adamcore *c, uint16_t a, uint8_t v, int commit)
{
    if (a < 0x8000) {
        switch (c->mem_ctrl & 3) {
        case 1: c->ram[a] = v; break;
        case 2: c->xram[a] = v; break;
        case 3:
            /* Mirrors mem_read_at's case 3 exactly; see the comment there. */
            if (a < 0x2000) {
                if (c->cv && c->sgm_bios_off) c->ram[a] = v;
                break;                        /* otherwise ROM */
            }
            if (!c->cv || c->sgm_ram_en) {
                c->ram[a] = v;
            } else if (a >= 0x6000) {
                c->ram[0x6000 | (a & 0x03FF)] = v;
            }
            break;
        default: break; /* ROM */
        }
        return;
    }
    switch ((c->mem_ctrl >> 2) & 3) {
    case 0: c->ram[a] = v; break;
    case 2: c->xram[a] = v; break;
    default:
        /* A cartridge device sees writes; a plain image does not. Reached
         * only from the Z80's bus -- machine_mem_write (adamcore_poke) stops
         * short of here on purpose, so a debugger memory edit cannot switch a
         * bank. */
        if (c->cart_ops && commit)
            c->cart_ops->write(c->cart_ops_ud, (uint16_t)(a - 0x8000), v);
        break;
    }
}

static void mem_write(void *ud, uint16_t a, uint8_t v)
{
    mem_write_at((adamcore *)ud, a, v, 1);
}

/* ---- controllers ---------------------------------------------------------- */

/* Keypad wire codes (active-low low-nibble patterns as read from the
 * controller port), from public ColecoVision interface documentation.
 * Index: 0-9, 10 = '*', 11 = '#', 12+ reserved/none. */
static const uint8_t keypad_code[16] = {
    0x0A, 0x0D, 0x07, 0x0C, 0x02, 0x03, 0x0E, 0x05,
    0x01, 0x0B, 0x09, 0x06, 0x0F, 0x0F, 0x0F, 0x0F
};

static uint8_t controller_read(adamcore *c, int portno)
{
    uint16_t s = c->joy[portno & 1];
    uint8_t hi = (uint8_t)(s >> 8);   /* joystick-mode byte, active low */
    uint8_t lo = (uint8_t)(s & 0xFF); /* keypad-mode byte, active low */

    if (c->cfg.swap_buttons) {
        uint8_t hf = (uint8_t)(hi & 0x40), lf = (uint8_t)(lo & 0x40);
        hi = (uint8_t)((hi & ~0x40) | lf);
        lo = (uint8_t)((lo & ~0x40) | hf);
    }

    if (c->joy_mode) /* joystick strobe: directions + left fire */
        return (uint8_t)(0xB0 | (hi & 0x4F));
    /* keypad strobe: encoded keypad + right fire */
    return (uint8_t)(0xB0 | (lo & 0x40) | keypad_code[lo & 0x0F]);
}

/* ---- I/O ------------------------------------------------------------------ */

/* Is an Opcode Super Game Module fitted and answering?
 *
 * Gated on the configuration, never on game_mode. An ADAM takes one too: its
 * memory is the ADAM's own (the map at $7F already does what the SGM's
 * does), so on an ADAM it adds only the AY, which games that need an SGM
 * (Adventure Island) look for. */
static int sgm_live(const adamcore *c)
{
    return c->cfg.sgm;
}

/* Port $52 reads the AY's register file. Served from the emulator-thread
 * mirror, masked the way the chip masks it, so a read never has to reach
 * across to the audio thread's synthesis state. */
static uint8_t ay_read_reg_mirror(const adamcore *c)
{
    ay8910 view;
    memset(&view, 0, sizeof view);
    memcpy(view.reg, c->ay_regs, sizeof view.reg);
    return ay_read_reg(&view, c->ay_addr);
}

static uint8_t io_read(void *ud, uint16_t port)
{
    adamcore *c = ud;
    uint8_t p = (uint8_t)port;

    switch (p & 0xE0) {
    case 0x20: return c->net_ctrl;
    case 0x40:
        /* $40-$5F. The Super Game Module decodes $50-$53 and nothing else
         * here; the rest of the block is unpopulated on every machine. */
        if (sgm_live(c) && p == 0x52)
            return ay_read_reg_mirror(c);
        return 0xFF;
    case 0x60:
        /* $7F is the ADAM's memory-map control. A ColecoVision has no such
         * register to read back -- see io_write. */
        return c->cv ? 0xFF : c->mem_ctrl;
    case 0xA0:
        if (p & 1) {
            uint8_t v = tms_read_status(&c->vdp);
            tms_int_pin(&c->vdp); /* reading status drops the INT line */
            return v;
        }
        return tms_read_data(&c->vdp);
    case 0xE0: return controller_read(c, (p >> 1) & 1);
    default: return 0xFF;
    }
}

static void io_write(void *ud, uint16_t port, uint8_t v)
{
    adamcore *c = ud;
    uint8_t p = (uint8_t)port;

    switch (p & 0xE0) {
    case 0x20:
        /* The ADAM decodes only A5-A7 here: $20-$3F all reach AdamNet's
         * control, as $60-$7F do the memory map below (the U.K. ADAM
         * Subscribers' Cartsoft disks switch the map through $78). */
        if (p == 0x3F || !c->cv) {
            uint8_t was = c->net_ctrl;
            c->net_ctrl = v;
            if ((was & 1) && !(v & 1))
                adamnet_reset(&c->an); /* reset on bit0 high->low */
        }
        break;
    case 0x40:
        if (!sgm_live(c)) break; /* stock console: nothing decodes $40-$5F */
        switch (p) {
        case 0x50: c->ay_addr = (uint8_t)(v & 0x0F); break;
        case 0x51:
            /* The mirror is the emulator thread's copy, kept because $52 is
             * a READ and the synthesis state belongs to the audio thread.
             * Resolving the latch here is also what lets the queue carry a
             * register number rather than a raw byte (see psg.h). */
            c->ay_regs[c->ay_addr] = v;
            psg_write_ay(&c->snd, c->cpu.cycles, c->ay_addr, v);
            break;
        case 0x53: c->sgm_ram_en = (uint8_t)(v & 1); break;
        default: break;
        }
        break;
    case 0x60:
        if (c->cv) {
            if (p != 0x7F) break;
            /* On a ColecoVision, $7F is the Super Game Module's BIOS/RAM
             * switch: bit 1 clear maps SGM RAM over the BIOS.
             *
             * It is NOT allowed to reach mem_ctrl. The SGM was built to
             * imitate the ADAM's map and the two values real SGM software
             * writes ($0F and $0D) happen to decode correctly, but that is
             * luck: mem_ctrl's bits 2-3 select the UPPER 32K, so any $7F
             * write whose bits 2-3 are not both set -- $02, say, which means
             * nothing but "BIOS on" to an SGM -- would make the cartridge
             * vanish from $8000-$FFFF. */
            if (sgm_live(c))
                c->sgm_bios_off = (uint8_t)(!(v & 0x02));
            break;
        }
        c->mem_ctrl = (uint8_t)(v & 0x0F);
        break;
    case 0x80: c->joy_mode = 0; break; /* keypad strobe */
    case 0xA0:
        if (p & 1) {
            tms_write_ctrl(&c->vdp, v);
            /* enabling IE while F is pending must raise the line */
            if (tms_int_pin(&c->vdp))
                z80_nmi(&c->cpu);
        } else {
            tms_write_data(&c->vdp, v);
        }
        break;
    case 0xC0: c->joy_mode = 1; break; /* joystick strobe */
    case 0xE0:
        sn_write_reg(&c->sn_mirror, v); /* emulator-thread copy */
        psg_write_sn(&c->snd, c->cpu.cycles, v);
        break;
    default: break;
    }
}

/* ---- reset ---------------------------------------------------------------- */

static void machine_reset(adamcore *c, int mode)
{
    z80_reset(&c->cpu);
    tms_reset(&c->vdp);
    c->net_ctrl = 0;
    c->joy_mode = 1;
    /* The Super Game Module sits on the expansion connector, which carries
     * /RESET -- so unlike the cartridge, it does see a console reset. Its RAM
     * comes back disabled and the BIOS comes back mapped. */
    c->sgm_ram_en = 0;
    c->sgm_bios_off = 0;
    c->ay_addr = 0;
    memset(c->ay_regs, 0, sizeof c->ay_regs);
    if (mode == 1) {
        /* game (ColecoVision) reset: OS7 + 24K RAM low, cartridge high */
        c->game_mode = 1;
        c->mem_ctrl = 0x0F;
    } else {
        /* computer reset: SmartWriter low, intrinsic RAM high */
        c->game_mode = 0;
        c->mem_ctrl = 0x00;
    }
    adamnet_reset(&c->an);

    /* Deliberately NOT c->cart_ops->reset(). The cartridge edge connector
     * carries no reset line -- neither the console's RESET button nor a
     * mode switch reaches a cartridge, so on hardware it simply never sees
     * one, and a device that reset itself here would be less accurate, not
     * more. For the FujiNet cartridge it would also be a protocol bug: its
     * client takes each transaction's sequence number from the value the
     * cartridge last acknowledged, precisely so a client restart cannot
     * replay a number the cartridge has already answered. Reset that and the
     * first transaction after a reset gets silence, and the stale reply still
     * sitting in the window reads as success. */
}

/* ---- ROM loading ---------------------------------------------------------- */

static int load_rom(const char *path, uint8_t *dst, size_t want)
{
    FILE *fp;
    size_t n;
    if (!path) return -1;
    fp = fopen(path, "rb");
    if (!fp) return -1;
    n = fread(dst, 1, want, fp);
    fclose(fp);
    return n == want ? 0 : -1;
}

/* In-memory image when the host provides one, else the file path. */
static int get_rom(const uint8_t *data, const char *path, uint8_t *dst,
                   size_t want)
{
    if (data) {
        memcpy(dst, data, want);
        return 0;
    }
    return load_rom(path, dst, want);
}

/* ---- public API ----------------------------------------------------------- */

adamcore *adamcore_create(const adamcore_config *cfg)
{
    adamcore *c = calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->cfg = *cfg;

    if (get_rom(cfg->os7_rom_data, cfg->os7_rom_path, c->os7,
                sizeof(c->os7)) != 0)
        goto fail;
    if (cfg->start_machine == ADAMCORE_MACHINE_ADAM) {
        if (get_rom(cfg->eos_rom_data, cfg->eos_rom_path, c->eos,
                    sizeof(c->eos)) != 0)
            goto fail;
        if (get_rom(cfg->wp_rom_data, cfg->wp_rom_path, c->wp,
                    sizeof(c->wp)) != 0)
            goto fail;
    } else {
        /* optional in cart-only sessions */
        get_rom(cfg->eos_rom_data, cfg->eos_rom_path, c->eos, sizeof(c->eos));
        get_rom(cfg->wp_rom_data, cfg->wp_rom_path, c->wp, sizeof(c->wp));
    }
    c->cart_size = 0;
    if (cfg->cart_path && cfg->cart_path[0]) {
        c->cart_size = cart_load(cfg->cart_path, c->cart);
        if (c->cart_size < 0)
            goto fail;
    }

    c->cv = (cfg->start_machine == ADAMCORE_MACHINE_CV);

    c->cpu.ud = c;
    c->cpu.mem_read = mem_read;
    c->cpu.mem_write = mem_write;
    c->cpu.io_read = io_read;
    c->cpu.io_write = io_write;

    palette_build(cfg->palette, c->palette_rgb);
    psg_reset(&c->snd, ADAM_CPU_CLOCK,
              (uint32_t)(cfg->audio_rate > 0 ? cfg->audio_rate : 44100),
              /* the AY joins with an SGM fitted (see sgm_live) */
              cfg->sgm);
    sn_reset(&c->sn_mirror);
    adamnet_init(&c->an, c);

    c->joy[0] = c->joy[1] = 0x7F7F;
    c->pending_reset = -1;
    machine_reset(c, cfg->start_machine == ADAMCORE_MACHINE_CV ? 1 : 0);
    return c;

fail:
    free(c);
    return NULL;
}

void adamcore_destroy(adamcore *c)
{
    if (!c) return;
    adamnet_shutdown(&c->an);
    free(c);
}

/* ---- frame-loop helpers (shared with debug.c's stepped loop) ------------- */

void machine_apply_pending_reset(adamcore *c)
{
    int reset = c->pending_reset;
    if (reset >= 0) {
        c->pending_reset = -1;
        machine_reset(c, reset);
    }
}

/* The VBlank interrupt asserts at the start of the first blanking line, so
 * the guest takes the NMI early in that line. Fire it BEFORE running that
 * line's CPU slice, not after -- firing after delivers it a whole line (228
 * T-states) late, at the start of the next line. That slip matters: DKJr's
 * per-frame VBlank ISR and its level-load both drive OS7's block-copy
 * (0x1CF0), which stages source/dest/count through a single fixed scratch,
 * PARAM_AREA (0x73BA), and is not re-entrant. A line-late NMI can land in
 * the window between PARAM_ filling 0x73BA and the copy reading it; the
 * ISR's own copy then overwrites the params and the load writes to a wild
 * VRAM address (>= 0x4000), whose high byte wraps into VDP *register*
 * writes and corrupts the whole display. */
void machine_vblank_nmi(adamcore *c)
{
    if (tms_vblank(&c->vdp)) {
        z80_nmi(&c->cpu);
        c->nmi_count++;
    }
}

void machine_line_end(adamcore *c, int line)
{
    if (c->line_cap_en && line >= 0 && line < ADAM_FRAME_LINES) {
        memcpy(c->line_cap_regs[line], c->vdp.regs, 8);
        c->line_cap_status[line] = c->vdp.status;
        c->line_cap_stamp[line] = c->frame_count + 1;
    }
    if (line < TMS_ACTIVE_H) {
        uint16_t *row = &c->fb[(line + ADAM_BORDER_TOP) * ADAMCORE_FB_WIDTH];
        int x;
        tms_render_line(&c->vdp, line);
        for (x = 0; x < ADAMCORE_FB_WIDTH; x++)
            row[x] = c->palette_rgb[c->vdp.line[x]];
    }
    adamnet_scan(&c->an);
}

int machine_frame_tail(adamcore *c)
{
    uint8_t bd;

    c->frame_count++;
    psg_publish(&c->snd, c->cpu.cycles);

    /* borders */
    bd = tms_backdrop(&c->vdp);
    {
        uint16_t bc = c->palette_rgb[bd];
        int i;
        for (i = 0; i < ADAM_BORDER_TOP * ADAMCORE_FB_WIDTH; i++)
            c->fb[i] = bc;
        for (i = (ADAMCORE_FB_HEIGHT - ADAM_BORDER_TOP) * ADAMCORE_FB_WIDTH;
             i < ADAMCORE_FB_HEIGHT * ADAMCORE_FB_WIDTH; i++)
            c->fb[i] = bc;
    }

    if (memcmp(c->fb, c->fb_prev, sizeof(c->fb)) != 0) {
        memcpy(c->fb_prev, c->fb, sizeof(c->fb));
        return 1;
    }
    return 0;
}

void adamcore_set_cart_ops(adamcore *c, const adamcore_cart_ops *ops, void *ud)
{
    c->cart_ops = ops;
    c->cart_ops_ud = ud;
    /* Power-on, not console reset: this is the moment the cartridge is
     * plugged in. machine_reset() explains why it is the only one. */
    if (ops && ops->reset)
        ops->reset(ud);
}

int adamcore_cart_insert(adamcore *c, const uint8_t *image, uint32_t size)
{
    int n = cart_fill(image, size, c->cart);
    if (n < 0) return -1;
    c->cart_size = n;
    return n;
}

uint8_t machine_mem_read(adamcore *c, uint16_t a)
{
    return mem_read_at(c, a, 0); /* no device side effects; see mem_read_at */
}

void machine_mem_write(adamcore *c, uint16_t a, uint8_t v)
{
    mem_write_at(c, a, v, 0); /* no device side effects; see mem_write_at */
}

int adamcore_run_frame(adamcore *c)
{
    int line;

    if (c->dbg_in_frame) {
        /* Finish the frame the debugger left partially executed so callers
         * always observe whole frames from this entry point. */
        int changed = 0;
        adamcore_debug_run(c, 0, 0, &changed);
        return changed;
    }

    machine_apply_pending_reset(c);

    c->frame_start_cycles = c->cpu.cycles;
    for (line = 0; line < ADAM_FRAME_LINES; line++) {
        uint64_t target;

        if (line == TMS_ACTIVE_H)
            machine_vblank_nmi(c);

        target =
            c->frame_start_cycles + (uint64_t)(line + 1) * ADAM_LINE_TSTATES;
        while (c->cpu.cycles < target)
            z80_step(&c->cpu);

        machine_line_end(c, line);
    }

    return machine_frame_tail(c);
}

const uint16_t *adamcore_framebuffer(const adamcore *c, int *w, int *h)
{
    if (w) *w = ADAMCORE_FB_WIDTH;
    if (h) *h = ADAMCORE_FB_HEIGHT;
    return c->fb;
}

int adamcore_render_audio(adamcore *c, int16_t *out, int nsamples)
{
    psg_render(&c->snd, out, nsamples);
    return nsamples;
}

void adamcore_inject_key(adamcore *c, uint8_t adam_char)
{
    uint32_t w = c->keyq_w;
    if (((w + 1) & (KEYQ_LEN - 1)) == (c->keyq_r & (KEYQ_LEN - 1)))
        return;
    c->keyq[w & (KEYQ_LEN - 1)] = adam_char;
    c->keyq_w = w + 1;
}

void adamcore_set_joystick(adamcore *c, int port, uint16_t state)
{
    if (port >= 0 && port < 2)
        c->joy[port] = state;
}

void adamcore_request_reset(adamcore *c, int mode)
{
    c->pending_reset = mode ? 1 : 0;
}
