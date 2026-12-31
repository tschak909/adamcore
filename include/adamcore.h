/*
 * adamcore - clean-room Coleco ADAM / ColecoVision emulator core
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
 */

#ifndef ADAMCORE_H
#define ADAMCORE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ADAMCORE_FB_WIDTH  256
#define ADAMCORE_FB_HEIGHT 212 /* 192 active + 10/10 vertical border */

typedef struct adamcore adamcore;

typedef enum {
    ADAMCORE_MACHINE_ADAM = 0, /* EOS / SmartWriter; reset mode 0 */
    ADAMCORE_MACHINE_CV   = 1  /* ColecoVision OS7 + cartridge; reset mode 1 */
} adamcore_machine;

#define ADAMCORE_OS7_ROM_SIZE 0x2000
#define ADAMCORE_EOS_ROM_SIZE 0x2000
#define ADAMCORE_WP_ROM_SIZE  0x8000

typedef struct {
    const char *os7_rom_path; /* 8K ColecoVision OS-7 BIOS (required) */
    const char *eos_rom_path; /* 8K ADAM EOS (required for ADAM mode) */
    const char *wp_rom_path;  /* 32K SmartWriter (required for ADAM mode) */
    const char *cart_path;    /* optional cartridge image, up to 32K */

    /* In-memory ROM images (exactly the ADAMCORE_*_ROM_SIZE bytes). When a
     * pointer is set it is used and the corresponding path is ignored, so a
     * host can embed the ROMs in its binary instead of shipping files. */
    const uint8_t *os7_rom_data;
    const uint8_t *eos_rom_data;
    const uint8_t *wp_rom_data;

    adamcore_machine start_machine;

    int boip_listen_port; /* AdamNet-over-TCP listener; 0 = off */
    /* IPv4 address the listener binds: NULL or "" = loopback only,
     * "0.0.0.0" = every interface. Read only when boip_listen_port > 0. */
    const char *boip_listen_addr;
    int palette;          /* 0..3 */
    int expansion;        /* controller expansion module 0..7 */
    int joystick_mode;    /* 0 none, 1 both ports, 2 port 2 only, 3 port 1 only */
    int swap_buttons;     /* 0/1 */
    int reverse_keypad;   /* 0/1 */

    /* Opcode Super Game Module: an AY-3-8910 on ports $50-$52 and a 24K RAM
     * expansion the cartridge enables through port $53. An ADAM has that
     * memory of its own, so there it adds only the AY. Absent (0) a
     * ColecoVision is a stock console: $2000-$5FFF open bus, $6000-$7FFF the real
     * 1K mirrored, and $50-$53 undecoded. */
    int sgm;

    /* The ADAM's memory expander, in K: 0 or 64 is Coleco's 64K. A larger one
     * (up to 2048) is made of 64K banks, and a program writes the number of
     * the one it wants to port $42 before it maps expansion memory with port
     * $7F. Rounded down to whole banks; adamcore_create fails outside that
     * range. A ColecoVision has none. */
    int memory_expander;
    int audio_rate;       /* host sample rate, e.g. 44100 */
} adamcore_config;

/* ---- cartridge devices ----------------------------------------------------
 * A device on the $8000-$FFFF window, for cartridges that are more than a
 * plain image: bank-switching mappers, and the FujiNet cartridge, whose
 * mailbox is decoded out of read addresses in the top of the window.
 *
 * `off` is a CART OFFSET, 0x0000-0x7FFF, not a CPU address -- matching the
 * convention the ColecoVision cartridge headers and mapper code use.
 *
 * read(commit)  commit = 1 is the Z80's bus cycle: fire hotspots, move banks.
 *               commit = 0 is adamcore_peek / adamcore_peek_block, i.e. every
 *               debugger memory view, disassembly line and trace entry. It
 *               must return the byte with nothing observable changed. Getting
 *               this wrong does not crash; it silently corrupts whatever the
 *               device is doing, only while someone is looking at it.
 *
 * write()       Always a real bus cycle -- adamcore_poke does NOT reach here,
 *               so a debugger memory edit cannot switch a bank. Note that the
 *               real ColecoVision cartridge port has no /RD or /WR: its chip
 *               selects are qualified by /MREQ and /RFSH only, so hardware
 *               cannot tell a read from a write. A device modelling a mapper
 *               should treat a write as an access too.
 *
 * reset()       POWER-ON ONLY. Called once from adamcore_set_cart_ops and
 *               never from a console reset, because the cartridge edge
 *               connector carries no reset line -- on hardware the cartridge
 *               simply never sees one. For the FujiNet cartridge this is load
 *               bearing: its client derives each transaction's sequence
 *               number from the value the cartridge last acknowledged, so
 *               that state has to survive a reset the client does not.
 *               May be NULL. */
typedef struct {
    uint8_t (*read)(void *ud, uint16_t off, int commit);
    void    (*write)(void *ud, uint16_t off, uint8_t v);
    void    (*reset)(void *ud);
} adamcore_cart_ops;

/* Installs a cartridge device, superseding cfg.cart_path and
 * adamcore_cart_insert entirely: the device owns the whole window. Calls
 * ops->reset once. Pass ops = NULL to uninstall and go back to the plain
 * image. */
void adamcore_set_cart_ops(adamcore *c, const adamcore_cart_ops *ops, void *ud);

/* Replaces the internally-served cartridge image mid-session -- what a host
 * needs for "insert cartridge" without tearing the machine down. Images
 * shorter than 32K are mirrored the way cfg.cart_path loading does; image =
 * NULL or size = 0 ejects. Returns the stored size, or -1 if size > 32K.
 *
 * This is NOT how a FujiNet network boot swaps images: with cart ops
 * installed the device owns its own window and this is inert. Nothing else is
 * disturbed -- no CPU, VDP or PSG reset, no bank-register change, no cart-ops
 * reset -- because a swap can land while the console is mid-instruction. */
int adamcore_cart_insert(adamcore *c, const uint8_t *image, uint32_t size);

/* The ADAM's expansion ROM, in its second slot: at $8000-$FFFF when a program sets
 * bits 3 and 2 of port $7F to 01. The ADAM starts one whose first two bytes are $66
 * and $99 at its third, before it looks for a disk or a data pack. Up to 32K, copied,
 * and a shorter one repeated as a cartridge is; image = NULL or size = 0 takes it
 * out, and the socket reads $FF. Nothing else is disturbed: reset the machine for it
 * to start. Returns the size, or -1 if it is over 32K or for a ColecoVision, which
 * has no such slot. */
int adamcore_set_expansion_rom(adamcore *c, const uint8_t *image, uint32_t size);

/* ---- a video chip on the host ----------------------------------------------
 * For a host that puts another video chip in the TMS9928A's place, such as the
 * F18A, which draws the picture as well.
 *
 * read(), write()  A bus cycle: port 0 is the data port ($BE), 1 the control
 *                  port ($BF: the status, when read).
 * line()           Scanline `line` begins, before the Z80 runs any of it: 0 to
 *                  261 in turn. The TMS9928A's picture is lines 0 to 191; its
 *                  interrupt comes as line 192 begins. What the Z80 wrote during
 *                  a line is there when the next one begins.
 * interrupt()      Whether the chip holds its interrupt pin active now. Asked
 *                  after each of the calls above; when it becomes active the Z80
 *                  gets its NMI.
 * reset()          The machine's reset. Also called by adamcore_set_video_ops.
 *                  May be NULL.
 *
 * Called on the emulation thread, inside the frame. Meanwhile adamcore draws
 * nothing: adamcore_framebuffer's picture stays as it was, adamcore_run_frame
 * returns 0, and the debugger's VDP calls are about the unused TMS9928A. ops =
 * NULL takes the chip out. Install it before the machine's first frame, or reset
 * the machine after: neither chip knows what was written to the other. */
typedef struct {
    uint8_t (*read)(void *ud, int port);
    void    (*write)(void *ud, int port, uint8_t v);
    void    (*line)(void *ud, int line);
    int     (*interrupt)(void *ud);
    void    (*reset)(void *ud);
} adamcore_video_ops;
void adamcore_set_video_ops(adamcore *c, const adamcore_video_ops *ops, void *ud);

/* ---- block devices on the host --------------------------------------------
 * Disk drives (AdamNet nodes 4-7) and data pack drives (node 8) served from
 * the host's own images, for a host that has no FujiNet. A node the host
 * serves never goes over BoIP.
 *
 * Blocks are 1K, numbered 0 to 65535: only the lower half of the DCB's number
 * counts, as for Coleco's drives. Each call names the node (4-8) and returns
 * the drive's status code: ADAMCORE_BLOCK_OK, or one of the errors below,
 * which EOS reads from the DCB's NODE_TYPE byte. status() returning
 * ADAMCORE_BLOCK_NO_DRIVE means the host has no drive at that node: it is left
 * to BoIP, or answers nothing, as an empty address does. Called on the
 * emulation thread, inside the frame.
 *
 * Node 8 can have a second data pack drive. Calls for it have `node` set to
 * its device number, ADAMCORE_BLOCK_TAPE2; a host with one data pack drive
 * returns ADAMCORE_BLOCK_NO_DRIVE for it, as for any node it doesn't know.
 * It is only asked for while the host serves the first (node 8). */
#define ADAMCORE_BLOCK_TAPE2     0x18
#define ADAMCORE_BLOCK_SIZE      1024
#define ADAMCORE_BLOCK_OK        0
#define ADAMCORE_BLOCK_BAD_BLOCK 1 /* the block can't be read (checksum) */
#define ADAMCORE_BLOCK_NO_BLOCK  2 /* no such block on the medium */
#define ADAMCORE_BLOCK_NO_MEDIA  3 /* the drive is empty */
#define ADAMCORE_BLOCK_NO_DRIVE  4

typedef struct {
    int (*status)(void *ud, int node);
    int (*read)(void *ud, int node, uint32_t block, uint8_t *buf);
    int (*write)(void *ud, int node, uint32_t block, const uint8_t *buf);
} adamcore_block_ops;

/* Installs (or, with ops = NULL, removes) the host's block devices. */
void adamcore_set_block_ops(adamcore *c, const adamcore_block_ops *ops,
                            void *ud);

/* ---- the printer on the host ----------------------------------------------
 * The ADAM's printer (AdamNet node 2), for a host that prints, or keeps, what
 * the guest sends it. `data` is as the guest sent it: ASCII and the printer's
 * control codes (carriage return, line feed, backspace, escape sequences, and
 * shift out / shift in, which make it print from right to left and back). It
 * is n bytes, 1 to ADAMCORE_PRINTER_MAX, and the printer is never busy. Called
 * on the emulation thread, inside the frame. While it is set the printer never
 * goes over BoIP; fn = NULL leaves it to BoIP again, or takes it away. */
#define ADAMCORE_PRINTER_MAX 16
typedef void (*adamcore_printer_fn)(void *ud, const uint8_t *data, int n);
void adamcore_set_printer(adamcore *c, adamcore_printer_fn fn, void *ud);

/* ---- the parallel printer card ----------------------------------------------
 * The cards that connect an ordinary printer to the ADAM (Orphanware's, Micro
 * Innovations'), on port $40. fn gets each byte the ADAM sends, one a call (n is
 * 1), as it comes: they are for whatever printer the program was set up for,
 * mostly an Epson. The printer is never busy. Called on the emulation thread,
 * inside the frame. It is apart from the ADAM's own printer, above, and both can
 * be there. fn = NULL takes the card out; a ColecoVision has none. */
void adamcore_set_parallel_printer(adamcore *c, adamcore_printer_fn fn, void *ud);

/* ---- the clock card ---------------------------------------------------------
 * The clock of Eve Electronics' SS-CC speech and clock card (ports $48-$4B),
 * which TDOS and other ADAM programs read and set. Times are local time, in
 * seconds since 1970-01-01 00:00. The clock knows a year's last two digits: 80 to
 * 99 are set as 1980 to 1999, 00 to 79 as 2000 to 2079. The day of the week
 * follows from the date, with 0 for Sunday until a program sets it otherwise. The
 * card speaks if it is given its speech chip's ROM as well; without it programs
 * find the chip ready, and hear nothing.
 *
 * get() is the time now; set(), which may be NULL, is told when a program sets
 * the clock, once for each digit it changes, and get() should go on from there.
 * Called on the emulation thread, inside the frame. ops = NULL takes the card
 * out. A ColecoVision has none. */
typedef struct {
    int64_t (*get)(void *ud);
    void    (*set)(void *ud, int64_t seconds);
} adamcore_clock_ops;
void adamcore_set_clock(adamcore *c, const adamcore_clock_ops *ops, void *ud);

/* The ROM of the clock card's speech chip, a General Instrument SP0256-AL2: 2048
 * bytes, copied, with the bits of a byte in either order. Call it after
 * adamcore_set_clock(), which takes the ROM out again. 0 if there is no card or
 * it is no such ROM; the card then stays silent. */
int adamcore_set_speech_rom(adamcore *c, const void *data, int size);

/* ---- the speech synthesizer --------------------------------------------------
 * The ADAM Speech Synthesizer, designed by Eric Pearson and sold by Lundy
 * Electronics: the clock card's speech chip on ports $43-$45, which programs
 * changed for it use. It fits an ADAM and a ColecoVision, and can be there beside
 * the clock card, but takes the place of a serial port at $44.
 *
 * fitted = 0 takes it out. rom is the SP0256-AL2's, as above; with NULL the
 * synthesizer is always ready, and silent. 0 if rom is no such ROM; it is then
 * fitted, and silent. A reset of the machine doesn't reach it: programs reset it
 * themselves. */
int adamcore_set_synthesizer(adamcore *c, int fitted, const void *rom, int size);

/* How loud both cards' speech is beside the sound chips, in per cent: 0 to 400, 100
 * from the start. What would be too loud is rounded off. */
void adamcore_set_speech_volume(adamcore *c, int percent);

/* ---- serial ports -----------------------------------------------------------
 * The serial cards made for the ADAM: a Signetics 2651 on four ports, starting
 * at $44 (Orphanware's port A, Eve's SP-1), $54 (port B, and its 80-column
 * unit), $4C (port C, and Eve's 80-column unit) or $5C (port D). Each is a card
 * of its own.
 *
 * send() gets each byte the ADAM sends, receive() gives the next one for it, or
 * -1 when there is none, and is only asked when the ADAM can take it; it may be
 * NULL. The speed the program sets is kept to. Called on the emulation thread,
 * inside the frame. ops = NULL takes the card out. Returns 0 if there can be no
 * card at that port, or in a ColecoVision. */
typedef struct {
    void (*send)(void *ud, uint8_t byte);
    int  (*receive)(void *ud);
} adamcore_serial_ops;
int adamcore_set_serial(adamcore *c, int port, const adamcore_serial_ops *ops,
                        void *ud);

/* ---- the modem --------------------------------------------------------------
 * Coleco's ADAMLink modem, on ports $5E and $5F: ADAMLink II, MADAM7, Kermit-80
 * and others dial and call with it. The host is the telephone line.
 *
 * dial() gets the number a program has dialled, its digits only, when no more
 * have come for 2.5 s; if more do come after that it is called again, with all of
 * them. hang_up() ends the call, or the attempt, and comes for every dial() (one
 * for several). carrier() is whether the far end is there: it can take as long as
 * it likes. send() gets each byte for it, receive() gives the next one from it, or
 * -1 when there is none, and is only asked when the ADAM can take it. All five are
 * needed. Called on the emulation thread, inside the frame.
 *
 * bps is the modem's speed. It was 300, which 0 is too; programs work with more,
 * as they wait for the modem and not for the time. ops = NULL takes the modem
 * out. It is where a serial port at $5C has its last two registers, and goes
 * before that. Returns 0 in a ColecoVision, or without one of the calls. */
#define ADAMCORE_MODEM_DIGITS 32
typedef struct {
    void (*dial)(void *ud, const char *number);
    void (*hang_up)(void *ud);
    int  (*carrier)(void *ud);
    void (*send)(void *ud, uint8_t byte);
    int  (*receive)(void *ud);
} adamcore_modem_ops;
int adamcore_set_modem(adamcore *c, const adamcore_modem_ops *ops, int bps, void *ud);
/* Another speed, also during a call. */
void adamcore_set_modem_speed(adamcore *c, int bps);

/* ---- hard drives --------------------------------------------------------------
 * Micro Innovations' IDE card (ports $01-$07 and $58-$5B) with one or two hard
 * drives, unit 0 and 1. The ADAM has no program for one in its ROMs: it starts
 * from a disk or a data pack with a hard disk system, such as AJM Software's.
 *
 * A drive is that many sectors of 512 bytes. For the drives AJM's system knows
 * they are 52275 (its 20 MB), 101920 (40 MB) or 147456 (64 MB): it gives the
 * drive its number of heads where the last one's belongs, so the drive needs one
 * more than it uses. read() and write() give 1, or 0 for an error; write may be
 * NULL for a drive that can't be written. Called on the emulation thread, inside
 * the frame. ops = NULL takes the drive away, and the card with the last one.
 * Drives aren't for changing while a program uses them. Returns 0 if there can be
 * no such drive, or in a ColecoVision. */
typedef struct {
    int (*read)(void *ud, uint32_t sector, uint8_t *buf);
    int (*write)(void *ud, uint32_t sector, const uint8_t *buf);
} adamcore_hard_drive_ops;
int adamcore_set_hard_drive(adamcore *c, int unit, const adamcore_hard_drive_ops *ops,
                            uint32_t sectors, void *ud);

/* Create loads the ROMs and, if configured, opens the BoIP listener.
 * Returns NULL on failure (missing/short ROM, unusable cartridge image). A
 * listener that can't be opened (its port is taken, say) is not one: the
 * machine runs without FujiNet, and adamcore_boip_connected() stays 0. */
adamcore *adamcore_create(const adamcore_config *cfg);
void      adamcore_destroy(adamcore *c);

/* Emulation-thread only. Runs one NTSC frame (262 lines x 228 T-states).
 * Returns 1 if the framebuffer changed since the previous call, else 0. */
int adamcore_run_frame(adamcore *c);

/* Emulation-thread only. RGB565, tightly packed, valid until the next
 * run_frame call. w and h receive ADAMCORE_FB_WIDTH/HEIGHT. */
const uint16_t *adamcore_framebuffer(const adamcore *c, int *w, int *h);

/* Emulation-thread only. Changes cfg.palette (0..3; anything else is 0, as at
 * create) while the machine runs. The framebuffer has the new colours after
 * the next run_frame. */
void adamcore_set_palette(adamcore *c, int palette);

/* Audio-thread safe. Synthesizes up to nsamples mono S16 samples at the
 * configured rate from the timestamped PSG write queue. Returns the number
 * of samples written (always nsamples; synthesizes silence/held tone if the
 * emulation thread is behind). */
int adamcore_render_audio(adamcore *c, int16_t *out, int nsamples);

/* Any-thread safe; queued and applied at the next frame boundary. */
void adamcore_inject_key(adamcore *c, uint8_t adam_char);
/* What is pressed on the hand controller in a port (0 or 1); 0x7F7F is
 * nothing. The high byte is the stick's, active low: bit 0 up, 1 right, 2 down,
 * 3 left, 6 the left button. In the low byte bit 6 is the right button, active
 * low, and bits 0-3 the key on the keypad: 0-9, 10 '*', 11 '#', 15 none. A Super
 * Action Controller's other two buttons are 12 (the third), 13 (the fourth)
 * and 14 (both) there. The rest of the bits are 1, but for bit 15. */
void adamcore_set_joystick(adamcore *c, int port, uint16_t state);
void adamcore_request_reset(adamcore *c, int mode); /* 0 = ADAM, 1 = CV */

/* Any-thread safe (one thread per port). Turns the spinner on a controller
 * port (0 or 1): the speed roller of a Super Action Controller, the steering
 * wheel, or one direction of the roller controller. `steps` is how far it has
 * turned since the last call, either way: a positive step is one that OS7's
 * UPDATE_SPINNER counts up. Each step interrupts the Z80, as on the console,
 * so only turn a spinner for a game that uses one. The steps are spread over
 * the next frame, ADAMCORE_SPINNER_MAX of them at most; a faster turn loses
 * the rest. */
#define ADAMCORE_SPINNER_MAX 12
void adamcore_turn_spinner(adamcore *c, int port, int steps);

/* ---- BoIP wire trace -------------------------------------------------------
 * Every byte that crosses the AdamNet-over-IP link, for a host's protocol
 * view. dir 1 is master -> FujiNet: one whole packet per call, made only
 * after the write succeeded. dir 0 is FujiNet -> master: raw socket reads,
 * so a packet can arrive split or several packets together; the host
 * re-frames them. Called on the emulation thread, inside the frame, so keep
 * it short. fn = NULL removes it. Both calls are emulation-thread only and
 * do nothing when the core has no BoIP listener. */
typedef void (*adamcore_boip_trace_fn)(void *ud, int dir, const uint8_t *buf,
                                       int len);
void adamcore_set_boip_trace(adamcore *c, adamcore_boip_trace_fn fn, void *ud);
/* 1 while a FujiNet client is connected to the BoIP listener, else 0. */
int  adamcore_boip_connected(const adamcore *c);

#ifdef __cplusplus
}
#endif

#endif /* ADAMCORE_H */
