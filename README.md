# adamcore

A clean-room, from-scratch emulator core for the Coleco ADAM and ColecoVision,
written in portable C99 and licensed under the GNU GPL v3.

adamcore is a library, not an application. It has no rendering, audio, or input
code of its own: the host embeds it, drives `adamcore_run_frame()`, blits the
RGB565 framebuffer, pulls audio samples, and injects input. The primary host is
the [fujinet-go-adam](https://github.com/FujiNetWIFI/fujinet-go-adam) Android
app; a small Linux CLI runner lives in `cli/` for development and testing.

## What it emulates

- Zilog Z80 CPU (documented and undocumented behavior, MEMPTR, Q register),
  validated against Tom Harte's SingleStepTests and ZEXDOC/ZEXALL
- TI TMS9928A VDP (modes 0–3, sprites, 256×212 output incl. borders)
- TI SN76489 PSG (pull-model resampling to the host audio rate)
- Opcode Super Game Module: AY-3-8910 and the 24K RAM expansion, mixed on the
  SN's timeline (ColecoVision only, off unless `cfg.sgm` is set)
- A cartridge-device vtable (`adamcore_cart_ops`) for mappers and for the
  FujiNet cartridge, whose mailbox is decoded out of cartridge reads
- Coleco ADAM memory switcher and ColecoVision I/O map
- ColecoVision cartridges
- A high-level AdamNet master: local keyboard device, plus "Bus over IP" (BoIP)
  forwarding of storage/network devices over loopback TCP to a connected
  [FujiNet](https://fujinet.online/) (fujinet-pc built for the ADAM target);
  a host can watch the wire both ways with `adamcore_set_boip_trace`

- Host-served block devices (`adamcore_set_block_ops`): the host can serve
  AdamNet's disk drives (nodes 4-7) and data pack drive (node 8) from its
  own images; a node the host declines still goes to FujiNet over BoIP

Out of scope (v1): printer, IDE, snapshots. Storage is served by the host
(above) or by FujiNet over BoIP.

## Provenance

This core was written without reference to any existing emulator's source code.
See [PROVENANCE.md](PROVENANCE.md) for the clean-room statement and the complete
list of reference documents.

No ROM images are included in or distributed with this repository.

## Building

```
cmake -B build && cmake --build build      # or: make
tools/fetch-test-data.sh                   # test vectors (needs network)
tools/run-all-tests.sh
```

## License

GPL-3.0-or-later. Copyright (C) 2026 Thomas Cherryhomes.
