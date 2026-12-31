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

/* Port $42: the 64K bank of the memory expander that port $7F maps. Past the
 * last one there is nothing: programs that count the banks by writing and
 * reading back (PowerPAINT) find the right size that way. */
static void xram_select(adamcore *c, uint8_t bank)
{
    if (c->xram_banks > 1)
        c->xram_bank = bank < c->xram_banks ? c->xram + bank * 0x10000L : NULL;
}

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
        case 2: return c->xram_bank ? c->xram_bank[a] : 0xFF;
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
    case 1: return c->xrom[a - 0x8000];
    case 2: return c->xram_bank ? c->xram_bank[a] : 0xFF;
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
        case 2: if (c->xram_bank) c->xram_bank[a] = v; break;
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
    case 1: break; /* the expansion ROM, not the cartridge */
    case 2: if (c->xram_bank) c->xram_bank[a] = v; break;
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
 * Index: 0-9, 10 = '*', 11 = '#', 15 = none. A Super Action Controller's
 * third and fourth buttons are on the same four lines, with two codes the
 * keypad doesn't use: 12 and 13, and 14 both of them. OS7 decodes those three
 * as no key, so its games read the port's bits (Super Action Baseball looks
 * for exactly these, both at once included). */
static const uint8_t keypad_code[16] = {
    0x0A, 0x0D, 0x07, 0x0C, 0x02, 0x03, 0x0E, 0x05,
    0x01, 0x0B, 0x09, 0x06, 0x04, 0x08, 0x00, 0x0F
};

/* A spinner gives the port two square waves a quarter turn apart
 * (ColecoVision Technical Manual III-6). One interrupts the Z80, once per
 * step with a very short pulse (VII-10, U7:8), and the other says which way.
 * On the port they are D4 and D5, whichever strobe is on, as OS7's
 * UPDATE_SPINNER ($1F88) reads them: D4 low is this port's step, D5 low
 * counts it down and high up. D7 is not the controller's either: it is the
 * gate that makes the step's pulse (U24 on the game board's schematic), low at
 * rest and high while D4 is low.
 *
 * Here the interrupt is held until the Z80 takes it, and D4 is low from then
 * until the port is read, so that a step is counted once: however long the
 * game had interrupts off, and if it comes while the game is busy with the
 * other port's. A step nobody takes is over when the next one comes, or after
 * two frames. */
static void spin_irq(adamcore *c)
{
    z80_set_irq(&c->cpu, (c->spin[0].low && !c->spin[0].taken) ||
                         (c->spin[1].low && !c->spin[1].taken), 0xFF);
}

static void spin_irq_ack(void *ud)
{
    adamcore *c = ud;
    c->spin[0].taken = c->spin[0].low;
    c->spin[1].taken = c->spin[1].low;
    spin_irq(c);
}

static void spin_step(adamcore *c, int port)
{
    c->spin[port].low = 1;
    c->spin[port].taken = 0;
    c->spin[port].age = 0;
    spin_irq(c);
}

/* After each line: the steps due by then, evenly over the frame. */
static void spin_line(adamcore *c, int line)
{
    int p;
    for (p = 0; p < 2; p++) {
        int n = c->spin[p].todo;
        if (n && (line + 1) * n / ADAM_FRAME_LINES != line * n / ADAM_FRAME_LINES)
            spin_step(c, p);
    }
}

/* After each frame: takes over what the host turned meanwhile. */
static void spin_frame(adamcore *c)
{
    int p;
    for (p = 0; p < 2; p++) {
        uint32_t turned = c->spin[p].turned;
        int32_t n = (int32_t)(turned - c->spin[p].seen);
        c->spin[p].seen = turned;
        if (c->spin[p].low && ++c->spin[p].age >= 2) {
            c->spin[p].low = 0;
            spin_irq(c);
        }
        if (n) c->spin[p].up = n > 0;
        if (n < -ADAMCORE_SPINNER_MAX) n = -ADAMCORE_SPINNER_MAX;
        if (n > ADAMCORE_SPINNER_MAX) n = ADAMCORE_SPINNER_MAX;
        c->spin[p].todo = n < 0 ? -n : n;
    }
}

static uint8_t spin_read(adamcore *c, int port, uint8_t v)
{
    if (c->spin[port].low && c->spin[port].taken) {
        v = (uint8_t)((v & ~0x10) | 0x80);
        if (!c->spin[port].up) v &= (uint8_t)~0x20;
        c->spin[port].low = 0;
    }
    return v;
}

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
        return (uint8_t)(0x30 | (hi & 0x4F));
    /* keypad strobe: encoded keypad + right fire */
    return (uint8_t)(0x30 | (lo & 0x40) | keypad_code[lo & 0x0F]);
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

/* How loud speech is beside the sound chips. Its samples are small but for short
 * peaks, and at a level that leaves those whole it is some 20 dB below music and
 * hard to hear. So it is louder, and the peaks are rounded off: above KNEE they
 * come closer and closer to TOP. The real cards' level isn't known. */
static int16_t speech_level(const adamcore *c, int v)
{
    enum { GAIN = 24, KNEE = 10000, TOP = 22000 };
    int a = (v < 0 ? -v : v) * GAIN * c->speech_volume / 100;
    if (a > KNEE)
        a = KNEE + (int)((int64_t)(TOP - KNEE) * (a - KNEE) / (a - KNEE + TOP - KNEE));
    return (int16_t)(v < 0 ? -a : a);
}

/* The speech chips, up to now. */
static void speech_run(adamcore *c)
{
    uint64_t to;
    if (!c->snd.speech_rate)
        return;
    to = c->cpu.cycles * SP0256_RATE / ADAM_CPU_CLOCK;
    while (c->snd.speech_pos < to)
        psg_speech(&c->snd, speech_level(c, sp0256_sample(&c->clock.speech) +
                                            sp0256_sample(&c->synth)));
}

/* The speech chips may have come or gone. */
static void speech_connect(adamcore *c)
{
    if (!c->clock.speech.fitted && !c->synth.fitted)
        c->snd.speech_rate = 0;
    else if (!c->snd.speech_rate) {
        c->snd.speech_pos = c->cpu.cycles * SP0256_RATE / ADAM_CPU_CLOCK;
        c->snd.speech_rate = SP0256_RATE;
    }
}

/* The ADAM Speech Synthesizer's ports, $43-$45. Its board decodes the address
 * but neither RD nor WR, so a read does what a write does: v is what is on the
 * bus. */
static int synth_port(const adamcore *c, uint8_t p)
{
    return c->synth_fitted && p >= 0x43 && p <= 0x45;
}

static void synth_strobe(adamcore *c, uint8_t p, uint8_t v)
{
    speech_run(c);
    if (p == 0x43)
        sp0256_load(&c->synth, v & 0x3F);
    else if (p == 0x45)
        sp0256_reset(&c->synth);
}

/* The host's video chip may have changed its interrupt pin. */
static void video_int(adamcore *c)
{
    uint8_t was = c->video_int;
    c->video_int = c->video_ops->interrupt(c->video_ops_ud) != 0;
    if (c->video_int && !was) {
        z80_nmi(&c->cpu);
        c->nmi_count++;
    }
}

/* The serial port at port p of $40-$5F, or NULL. */
static usart2651 *serial_at(adamcore *c, uint8_t p)
{
    return (p & 4) ? &c->serial[(p >> 3) & 3] : NULL;
}

static uint8_t io_read(void *ud, uint16_t port)
{
    adamcore *c = ud;
    uint8_t p = (uint8_t)port;

    if (ide_port(p) && ide_fitted(&c->hd))
        return ide_read(&c->hd, p);

    switch (p & 0xE0) {
    case 0x20: return c->net_ctrl;
    case 0x40:
        /* $40-$5F. The Super Game Module decodes $50-$53 and nothing else
         * here; the rest of the block is unpopulated on every machine. */
        if (sgm_live(c) && p == 0x52)
            return ay_read_reg_mirror(c);
        if ((p & 0xFC) == 0x48) {
            speech_run(c);
            return eveclock_read(&c->clock, p & 3);
        }
        if (synth_port(c, p)) {
            synth_strobe(c, p, 0xFF);
            /* only the lowest data line is driven */
            return p == 0x44 ? (uint8_t)(0xFE | sp0256_full(&c->synth)) : 0xFF;
        }
        if ((p & 0xFE) == 0x5E && c->modem.ops.send)
            return adamlink_read(&c->modem, p & 1, c->cpu.cycles, ADAM_CPU_CLOCK);
        if (serial_at(c, p))
            return usart2651_read(serial_at(c, p), p & 3, c->cpu.cycles, ADAM_CPU_CLOCK);
        return 0xFF;
    case 0x60:
        /* $7F is the ADAM's memory-map control. A ColecoVision has no such
         * register to read back -- see io_write. */
        return c->cv ? 0xFF : c->mem_ctrl;
    case 0xA0:
        if (c->video_ops) {
            uint8_t v = c->video_ops->read(c->video_ops_ud, p & 1);
            video_int(c);
            return v;
        }
        if (p & 1) {
            uint8_t v = tms_read_status(&c->vdp);
            tms_int_pin(&c->vdp); /* reading status drops the INT line */
            return v;
        }
        return tms_read_data(&c->vdp);
    case 0xE0: return spin_read(c, (p >> 1) & 1, controller_read(c, (p >> 1) & 1));
    default: return 0xFF;
    }
}

static void io_write(void *ud, uint16_t port, uint8_t v)
{
    adamcore *c = ud;
    uint8_t p = (uint8_t)port;

    if (p == 0x42 && !c->cv)
        xram_select(c, v); /* nothing else decodes it */
    if (ide_port(p) && ide_fitted(&c->hd)) {
        ide_write(&c->hd, p, v);
        return;
    }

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
        if (p == 0x40) {
            /* Read, its bit 0 is 1 when the printer can take a byte: always,
             * which is also what a port with nothing there reads as. */
            if (c->parallel) c->parallel(c->parallel_ud, &v, 1);
            break;
        }
        if ((p & 0xFC) == 0x48) {
            speech_run(c);
            eveclock_write(&c->clock, p & 3, v);
            break;
        }
        if (synth_port(c, p)) {
            synth_strobe(c, p, v);
            break;
        }
        if ((p & 0xFE) == 0x5E && c->modem.ops.send) {
            adamlink_write(&c->modem, p & 1, v, c->cpu.cycles, ADAM_CPU_CLOCK);
            break;
        }
        if (serial_at(c, p)) {
            usart2651_write(serial_at(c, p), p & 3, v, c->cpu.cycles, ADAM_CPU_CLOCK);
            break;
        }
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
        if (c->video_ops) {
            c->video_ops->write(c->video_ops_ud, p & 1, v);
            video_int(c);
            break;
        }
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
    int i;
    z80_reset(&c->cpu);
    tms_reset(&c->vdp);
    if (c->video_ops && c->video_ops->reset)
        c->video_ops->reset(c->video_ops_ud);
    c->video_int = 0;
    eveclock_reset(&c->clock);
    sp0256_reset(&c->clock.speech);
    for (i = 0; i < 4; i++)
        usart2651_reset(&c->serial[i]);
    adamlink_reset(&c->modem, c->cpu.cycles);
    ide_reset(&c->hd);
    c->net_ctrl = 0;
    c->joy_mode = 1;
    c->spin[0].low = c->spin[1].low = 0; /* z80_reset dropped the interrupt */
    /* The Super Game Module sits on the expansion connector, which carries
     * /RESET -- so unlike the cartridge, it does see a console reset. Its RAM
     * comes back disabled and the BIOS comes back mapped. */
    c->sgm_ram_en = 0;
    c->sgm_bios_off = 0;
    c->ay_addr = 0;
    memset(c->ay_regs, 0, sizeof c->ay_regs);
    /* The memory expander keeps what is in it: CP/M's RAM disk outlives a
     * reset. That the bank goes back to 0 is a choice (the number is kept on
     * the memory card, and no manual for one was found); the CP/M and TDOS
     * versions that use it set it themselves. */
    xram_select(c, 0);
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

void adamcore_set_clock(adamcore *c, const adamcore_clock_ops *ops, void *ud)
{
    speech_run(c);
    memset(&c->clock, 0, sizeof c->clock);
    if (ops && !c->cv) {
        c->clock.ops = *ops;
        c->clock.ud = ud;
    }
    eveclock_reset(&c->clock);
    speech_connect(c);
}

int adamcore_set_speech_rom(adamcore *c, const void *data, int size)
{
    int ok;
    speech_run(c);
    ok = c->clock.ops.get && sp0256_set_rom(&c->clock.speech, data, size);
    speech_connect(c);
    return ok;
}

int adamcore_set_synthesizer(adamcore *c, int fitted, const void *rom, int size)
{
    int ok;
    speech_run(c);
    ok = sp0256_set_rom(&c->synth, fitted ? rom : NULL, size);
    c->synth_fitted = fitted != 0;
    speech_connect(c);
    return ok || !fitted || !rom;
}

void adamcore_set_parallel_printer(adamcore *c, adamcore_printer_fn fn, void *ud)
{
    c->parallel = c->cv ? NULL : fn;
    c->parallel_ud = ud;
}

int adamcore_set_serial(adamcore *c, int port, const adamcore_serial_ops *ops,
                        void *ud)
{
    usart2651 *u;
    if ((port & ~0x18) != 0x44 || c->cv || (ops && !ops->send))
        return 0;
    u = serial_at(c, (uint8_t)port);
    memset(u, 0, sizeof *u);
    if (ops) {
        u->ops = *ops;
        u->ud = ud;
    }
    usart2651_reset(u);
    return 1;
}

int adamcore_set_modem(adamcore *c, const adamcore_modem_ops *ops, int bps, void *ud)
{
    if (c->cv || bps < 0 || (ops && (!ops->dial || !ops->hang_up || !ops->carrier ||
                                     !ops->send || !ops->receive)))
        return 0;
    adamlink_reset(&c->modem, c->cpu.cycles); /* the old one's call ends */
    memset(&c->modem, 0, sizeof c->modem);
    if (ops) {
        c->modem.ops = *ops;
        c->modem.ud = ud;
    }
    c->modem.bps = bps ? bps : 300;
    adamlink_reset(&c->modem, c->cpu.cycles);
    return 1;
}

void adamcore_set_modem_speed(adamcore *c, int bps)
{
    if (bps > 0)
        c->modem.bps = bps;
}

void adamcore_set_speech_volume(adamcore *c, int percent)
{
    speech_run(c);
    c->speech_volume = percent < 0 ? 0 : percent > 400 ? 400 : percent;
}

int adamcore_set_hard_drive(adamcore *c, int unit, const adamcore_hard_drive_ops *ops,
                            uint32_t sectors, void *ud)
{
    if (unit < 0 || unit > 1 || c->cv || (ops && (!ops->read || sectors == 0)))
        return 0;
    ide_fit(&c->hd, unit, ops, sectors, ud);
    return 1;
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
    c->speech_volume = 100;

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

    if (cfg->memory_expander != 0 &&
        (cfg->memory_expander < 64 || cfg->memory_expander > 2048))
        goto fail;
    c->xram_banks = !c->cv && cfg->memory_expander ? cfg->memory_expander / 64 : 1;
    c->xram = calloc((size_t)c->xram_banks, 0x10000);
    if (!c->xram)
        goto fail;
    c->xram_bank = c->xram;
    memset(c->xrom, 0xFF, sizeof c->xrom);

    c->cpu.ud = c;
    c->cpu.mem_read = mem_read;
    c->cpu.mem_write = mem_write;
    c->cpu.io_read = io_read;
    c->cpu.io_write = io_write;
    c->cpu.irq_ack = spin_irq_ack;
    /* Both machines hold /WAIT for one clock in every M1 cycle: ADAM
     * Technical Reference Manual p. 26, ColecoVision Technical Manual VII-8. */
    c->cpu.m1_wait = 1;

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
    free(c->xram);
    free(c);
    return NULL;
}

void adamcore_destroy(adamcore *c)
{
    if (!c) return;
    adamnet_shutdown(&c->an);
    free(c->xram);
    free(c);
}

void adamcore_set_palette(adamcore *c, int palette)
{
    c->cfg.palette = palette;
    palette_build(palette, c->palette_rgb);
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
void machine_line_begin(adamcore *c, int line)
{
    if (c->video_ops) {
        c->video_ops->line(c->video_ops_ud, line);
        video_int(c);
    } else if (line == TMS_ACTIVE_H && tms_vblank(&c->vdp)) {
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
    if (line < TMS_ACTIVE_H && !c->video_ops) {
        uint16_t *row = &c->fb[(line + ADAM_BORDER_TOP) * ADAMCORE_FB_WIDTH];
        int x;
        tms_render_line(&c->vdp, line);
        for (x = 0; x < ADAMCORE_FB_WIDTH; x++)
            row[x] = c->palette_rgb[c->vdp.line[x]];
    }
    adamnet_scan(&c->an);
    spin_line(c, line);
}

int machine_frame_tail(adamcore *c)
{
    uint8_t bd;

    c->frame_count++;
    spin_frame(c);
    adamlink_run(&c->modem, c->cpu.cycles, ADAM_CPU_CLOCK);
    speech_run(c);
    psg_publish(&c->snd, c->cpu.cycles);

    if (c->video_ops)
        return 0;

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

void adamcore_set_video_ops(adamcore *c, const adamcore_video_ops *ops, void *ud)
{
    c->video_ops = ops;
    c->video_ops_ud = ud;
    c->video_int = 0;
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

int adamcore_set_expansion_rom(adamcore *c, const uint8_t *image, uint32_t size)
{
    return c->cv ? -1 : cart_fill(image, size, c->xrom);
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

        machine_line_begin(c, line);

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

void adamcore_turn_spinner(adamcore *c, int port, int steps)
{
    if (port >= 0 && port < 2)
        c->spin[port].turned += (uint32_t)steps;
}

void adamcore_request_reset(adamcore *c, int mode)
{
    c->pending_reset = mode ? 1 : 0;
}
