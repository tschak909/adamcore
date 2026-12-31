# Provenance

adamcore is a clean-room implementation. It was written **without consulting the
source code of any existing ADAM/ColecoVision emulator**. In particular, the
source of AdamEm (Marcel de Kogel) and AdamEmSDL (Geoff Oltmans' SDL port),
which this core functionally replaces inside fujinet-go-adam, was never opened
during development. The compiled `adamem` binary was used only as a black-box
oracle (screen output, audio output, and loopback packet captures were compared
A/B); its source was not read.

All lookup tables in this repository (palette, flag tables, etc.) are derived
from datasheets or first principles as documented in source comments — none are
copied from another program, but for the letters of the optional 80-column
terminal (`font_h19.h`, below).

## Cartridge devices are out of tree

`adamcore_cart_ops` is a vtable the *host* fills in. adamcore models the
console; it ships no cartridge-mapper knowledge at all, and the flat image
loading in `cart.c` is the whole of what it knows about cartridges.

This is deliberate and is part of the clean-room position, not merely a
layering preference. The established ColecoVision mappers -- MegaCart,
Activision, X-in-1, the Opcode Super Game Cart -- are modelled in
`colmap.c`, which lives in `fujinet-firmware` (BSD-3-Clause, same author) and
whose comments state plainly that it matches MAME's handlers on purpose,
because being byte-compatible with MAME is what makes its cartridge soak test
meaningful. That is emulator-behaviour-derived knowledge. Bringing it into
this repository would make the statement above false, so it stays on the
host's side of the vtable, where its own provenance is recorded and correct.

The AY-3-8910 added for the Super Game Module was written from the GI data
sheet listed below. No emulator implementation of it -- MAME, openMSX,
blueMSX, ColEm or any other -- was opened or consulted.

## Reference materials consulted

Hardware documentation:

- Coleco ADAM Technical Reference Manual (Coleco Industries) — AdamNet PCB/DCB
  protocol, memory switcher, I/O map, device numbering, the printer's buffer
  and control codes
- Coleco ColecoVision Technical Manual (Coleco Industries) — with the ADAM
  manual, the wait state on every M1 cycle; the spinner interface (III-6, and
  the scope pictures on VII-10 and VII-11)
- Coleco's schematic of the ADAM's game board ("Schematic Delta Game", revision
  D4) — the controller ports' D7
- Zilog Z80 CPU User Manual (UM008011)
- Sean Young, *The Undocumented Z80 Documented* — undocumented opcodes and flag
  behavior (X/Y flags, MEMPTR)
- David Banks (hoglet), *The Undocumented Z80 Documented* addenda and published
  research on SCF/CCF (Q register) and interrupted block-instruction flags;
  Patrik Rak's public Q-register findings
- Texas Instruments TMS9918A/TMS9928A/TMS9929A Video Display Processors
  datasheet and *Video Display Processors Programmer's Guide*
- Texas Instruments SN76489 datasheet and published ColecoVision-specific notes
  on the noise LFSR configuration
- Public ColecoVision technical documentation: I/O port map, cartridge header
  conventions, controller/keypad encodings, the cartridge and expansion
  connector pinouts (which is where the rule that a cartridge never sees the
  console's reset line, while an expansion module does, comes from)
- General Instrument AY-3-8910/8912 Programmable Sound Generator data sheet:
  register map and register widths, the 16-level logarithmic amplitude
  control and its 5-bit envelope resolution, the envelope shape decode
  (CONTINUE / ATTACK / ALTERNATE / HOLD), the tone, noise and envelope
  dividers, and the 17-bit noise shift register
- Published Opcode Super Game Module documentation: ports $50-$53, the $7F
  bit-1 BIOS/RAM switch, the 24K expansion at $2000-$7FFF, and the AY clock

- The terminal in the 80-column units (`h19.c`): the manual of Eve's VD-MB (its
  escape sequences, the cursor's modes and Eve's own ESC f and ESC g), that of
  ROMAC's H19MK101, a board that is an H19 as well (the other sequences, what ESC Y
  does with a line or column there isn't, the 8x10 cell), the notes on programming
  the H19 of the Society of Eight Bit Computer Heathkitters (inserting and
  deleting lines, tab stops, line 25) and TDOS's manual. No emulator's source was
  read. What they leave open is listed in `h19.c`.
- Its characters (`font_h19.h`) are the one table here that is copied from another
  program: the font lat1-10 of the Linux console, from the kbd package,
  GPL-2.0-or-later. It is a font and not an H19's, whose ROM wasn't used. The
  graphics characters were drawn after a chart of them.

Test material (behavioural, not source):

- `super_game_module_test.rom` (Oscar Toledo G., 2013) -- a ColecoVision
  program that probes the Super Game Module and reports what it finds. It is
  a *test of the hardware*, run on this core the way it runs on a console;
  reading what a diagnostic ROM asserts about a machine is learning about the
  machine, not about any emulator. It confirms the base 1K and its mirror,
  SGM detection through port $53, the 24K at $2000-$7FFF, the lower-8K
  BIOS/RAM swap through port $7F, and the AY. This core reaches "TEST
  COMPLETED!"; with the SGM absent it correctly reports "NO SUPER GAME
  MODULE DETECTED".
- CoolCV (Oscar Toledo G.) was used ONLY as a black-box A/B oracle: the same
  test ROM run in it, the two screens compared. Its binary was not
  disassembled and no part of its implementation was examined -- it is
  closed-source, and deriving behaviour from another emulator is exactly what
  the clean-room statement above excludes. Same use, and same limit, as is
  already recorded for ADAMEm.
- MAME 0.281 was used in the same way for the Super Action Controller's
  buttons: a small program that shows the controller ports' bytes was run in
  both, and what it showed compared. MAME's source was not read.

Test material:

- Tom Harte / SingleStepTests Z80 test vectors (MIT license) — fetched by
  `tools/fetch-test-data.sh`, not vendored
- Frank Cringle's ZEXDOC/ZEXALL Z80 instruction exercisers (GPL) — fetched, not
  vendored

Author's own prior work (GPLv3, same author, reused by right):

- fujinet-pc / fujinet-firmware ADAM target (`lib/bus/adamnet`,
  `lib/device/adamnet`, `lib/hardware/BoIPChannel.cpp`) — the authoritative
  reference for the AdamNet "Bus over IP" (BoIP) wire protocol this core's
  `boip.c` implements the master side of, and for the TCP channel's
  connection/reconnection semantics
- The same repository's ADAM disk images (`lib/media/disk/AdamDSK.cpp`) —
  that a `.dsk` file's sectors are 5:1 interleaved, for `media.c`. That files of
  256K named `.dsk` are data packs, in order, was seen in the files themselves
- The author's "All About AdamNet" protocol reference — packet types,
  timings, and byte-exact transaction traces
- fujinet-config sources (`src/adam`) — the guest-side expectations of the
  Fuji character-device DCB contract (e.g. status 0x8C = no data)

Interoperability analysis of shipped firmware (not emulator source):

- The Coleco EOS ROM's own AdamNet code paths were observed (via this
  core's trace tooling) and, where necessary, disassembled to pin down the
  Z80-visible master contract: PCB location and pointer variable, the
  0x80|command completion convention, EOS ownership of the DCB table, the
  DCB ADDRESS CODE field, and EOS's completion/retry status handling.
  This is behavioral analysis of the software adamcore must run — no
  emulator source was involved.
- The memory expander's bank port ($42) comes from Micro Innovations' ADAM I/O
  address map and from reading how programs size and use the memory: a CP/M 2.2
  changed for big expanders, TDOS, AJM Software's RAM Test, PowerPAINT and Megadisk. That the
  port's decoder keeps no bank number itself comes from the programmable
  logic of the MIB238 and EXPAnDDR boards (https://github.com/epearsoe).
- The expansion ROM (in the upper half of memory with bits 3 and 2 of port $7F
  as 01) is in the ADAM Technical Reference Manual. That one is started at $8002 if
  it begins with $66 $99 comes from SmartWriter's ROM, disassembled. Repeating one
  shorter than 32K is a choice.
- What is on an empty disk or data pack (`blank.c`) was seen by having
  SmartBASIC's INIT make them, and on an unused Coleco data pack, whose last
  block isn't counted as free. The disks' 5:1 interleave is FujiNet's (below).
- What a new hard drive needs in its first sector for AJM Software's hard disk
  system to start from its disk, and the drive's table there, come from
  disassembling that system, version 5.0. The program in that sector was written
  for this, and holds nothing of AJM's.
- The ColecoVision OS7 ROM's UPDATE_SPINNER ($1F88) was disassembled the same
  way, for the two controller port bits it reads a spinner's step and
  direction from.
- OS7's keypad decoder ($1F79) and its table ($10F5) were read the same way:
  codes 0, 4 and 8 decode as no key. Super Action Baseball's own code reads the
  Super Action Controller's third and fourth buttons as 4 and 8, and as 0 when
  both are pressed; Spy Hunter's looks for 4 and 8 too.
- Coleco's ADAM checkout cartridge (1982) was disassembled for how it reads the
  hand controllers: it compares the whole byte with $7F and $3F.
- The clock of Eve Electronics' SS-CC card (ports $48-$4B) comes from reading
  how TDOS reads and sets it and how ADAMtalk reads it, and from the card's own
  manual (the digits' order, and Sunday as day 0; Orphanware's clock program
  counts from Monday). Eve's own ml-ss-cc driver makes the same accesses. That
  the data lines the clock lacks read as 3 comes from a TDOS utility that takes
  30H off the byte and masks nothing.
- The card's speech chip, a General Instrument SP0256-AL2 (the name is on Eric
  Pearson's test disk for the card), and how ADAMtalk and Eve's driver hand it a
  sound. The chip itself comes from Radio Shack's SP0256-AL2 data sheet (the
  handshake, the clock, 12 poles, and that the last sound goes on until a
  pause), General Instrument's SP0250 Applications Manual of June 1982 (the
  filter's equation, its coefficient ROM, amplitude's exponent, both sources)
  and "SP0256 Instruction Set" by Joe Zbiciak and Frank Palazzolo (revised
  23 September 2000), a description in prose of what they found on the chip.
  That coefficients are signed numbers and not a sign and a magnitude, as the
  SP0250's are, was seen in the AL2 ROM: only so do its vowels have a vowel's
  resonances. General Instrument's internal design specification, which is on
  the web, is marked as not for circulation and was not read. No emulator's
  source was. The noise's generator and the output's level are guesses.
- The ADAM Speech Synthesizer (ports $43-$45) comes from Eric Pearson's manual
  for it and his test programs, printed there, and from the copper of the board's
  published Gerber files, followed from pin to pin, with the expansion
  connector's pins from Coleco's schematic of the game board: that $44's lowest
  bit is the chip's LRQ and no other data line is driven, that all eight address
  lines are decoded but not RD or WR, that six data lines reach the chip, and that
  only $45 resets it.
- The serial cards' chip and ports ($44, $4C, $54, $5C) come from TDOS's
  installation manual, which names the four as ports A to D, and from how TDOS
  starts and polls them: the read of the last port, two writes to the one
  before it and one to the last are a Signetics 2651's, and the values fit the
  speeds the manual gives (2400 and 19200 baud). The registers are as in
  Signetics' data sheet for the 2651. That carrier and data set ready read as
  1 is a choice.
- Coleco's ADAMLink modem (`adamlink.c`; ports $5E and $5F) comes from Micro
  Innovations' I/O address map, for the ports, and from the modem routines of
  ADAMLink II, MADAM7, Kermit-80 and Modem Chess, disassembled: what they write
  after a reset, how they poll, and that the hook, and the pulses of a number they
  dial (60 ms and 40 ms), are bit 1 of the command. All that is an Intel 8251's; its
  registers are as in Intel's data sheet. The speed, 300 baud with the clock divided
  by 64, is the modem's. What RTS does, which they turn off for a moment, isn't
  known, and the line's other times are choices. No emulator's source was read.
- The parallel printer cards' port ($40) comes from Micro Innovations' "Detailed
  Coleco ADAM Computer I/O Address Map", revision 3.2, and from the printer
  routines of some twenty programs for the ADAM (SmartBASIC 1.2, TDOS, ADAMCALC,
  PowerPAINT, Orphanware's Fastpatch and others), which all do the same: wait
  until bit 0 of a read is 1, then write the byte. No emulator's source was read.
- Micro Innovations' IDE hard drive card (ports $01-$07, $58-$5B) comes from
  disassembling AJM Software's hard disk system for it, versions 3.9 and 5.0:
  the registers' order, the data's two halves and which one moves the word, the
  commands it gives and the bits it waits for. What the drive itself does with
  them is as in the ATA standard. That software gives the number of heads where
  the standard has the last head's number, so its drives are laid out with a
  head more than it uses. No emulator's source was read. MAME's ADAM has this
  card too, and was only run: a drive prepared here works there.
- That the drives take only the lower half of a block's number was seen by running
  a small boot program with Coleco's own drive firmware in MAME, from a disk and
  from a data pack, reading and writing. No emulator's source was read.

Contributed from BMAdam (https://github.com/jhonnaker1/bmadam), and NOT
clean-room -- recorded here so it can be judged, or dropped:

- The ADAM's I/O port decode on A5-A7 (`io_write`: $20-$3F reach AdamNet's
  control and $60-$7F the memory map, on an ADAM). The behaviour was found
  black-box (the U.K. ADAM Subscribers' Cartsoft disks switch the map with
  `OUT ($78),3`, and run in MAME but not here), but the decode itself was
  taken from reading MAME's ADAM driver source (`src/mame/coleco/adam.cpp`,
  `iorq_w`). The ADAM TRM's scanned schematics (Appendix 4) were too
  degraded to confirm it from Coleco's own documents.

This file is updated whenever a new reference is consulted.
