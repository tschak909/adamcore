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
    const char *cart_path;    /* optional cartridge image */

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
     * expansion the cartridge enables through port $53. ColecoVision only;
     * ignored for ADAM, which has that memory of its own. Absent (0) the
     * machine is a stock console: $2000-$5FFF open bus, $6000-$7FFF the real
     * 1K mirrored, and $50-$53 undecoded. */
    int sgm;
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

/* ---- block devices on the host --------------------------------------------
 * Disk drives (AdamNet nodes 4-7) and data pack drives (node 8) served from
 * the host's own images, for a host that has no FujiNet. A node the host
 * serves never goes over BoIP.
 *
 * Blocks are 1K. Each call names the node (4-8) and returns the drive's
 * status code: ADAMCORE_BLOCK_OK, or one of the errors below, which EOS reads
 * from the DCB's NODE_TYPE byte. status() returning ADAMCORE_BLOCK_NO_DRIVE
 * means the host has no drive at that node: it is left to BoIP, or answers
 * nothing, as an empty address does. Called on the emulation thread, inside
 * the frame. */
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

/* Create loads the ROMs and, if configured, opens the BoIP listener.
 * Returns NULL on failure (missing/short ROM, socket error). */
adamcore *adamcore_create(const adamcore_config *cfg);
void      adamcore_destroy(adamcore *c);

/* Emulation-thread only. Runs one NTSC frame (262 lines x 228 T-states).
 * Returns 1 if the framebuffer changed since the previous call, else 0. */
int adamcore_run_frame(adamcore *c);

/* Emulation-thread only. RGB565, tightly packed, valid until the next
 * run_frame call. w and h receive ADAMCORE_FB_WIDTH/HEIGHT. */
const uint16_t *adamcore_framebuffer(const adamcore *c, int *w, int *h);

/* Audio-thread safe. Synthesizes up to nsamples mono S16 samples at the
 * configured rate from the timestamped PSG write queue. Returns the number
 * of samples written (always nsamples; synthesizes silence/held tone if the
 * emulation thread is behind). */
int adamcore_render_audio(adamcore *c, int16_t *out, int nsamples);

/* Any-thread safe; queued and applied at the next frame boundary. */
void adamcore_inject_key(adamcore *c, uint8_t adam_char);
void adamcore_set_joystick(adamcore *c, int port, uint16_t state);
void adamcore_request_reset(adamcore *c, int mode); /* 0 = ADAM, 1 = CV */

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
