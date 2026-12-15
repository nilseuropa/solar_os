# Uxn core provenance

SolarOS vendors the Uxn console core from:

- Project: Uxn (Uxncli, the Varvara 79K console emulator)
- Upstream: https://git.sr.ht/~rabbits/uxn
- Retrieved: 2026-12-13
- License: © 2021-2026 Devine Lu Linvega, Andrew Alderwick, Andrew Richards,
  Eiríkr Åsheim, Sigrid Solveig Haflínudóttir. The notice at the top of
  `uxn_core.h` is the upstream license.

`uxn_core.h` adapts the interpreter, device dispatch and devices from
upstream `uxncli.c` and `uxn2.c`. The local changes are:

- `main()` moved to the integrating module (`modules/uxn/main/main.c`).
- stdio, dirent and time calls are routed through the `uxn_platform.h` seam;
  a port implements that seam and includes `uxn_core.h` from exactly one
  translation unit. Stateful File-device calls carry the device id (0 or 1)
  so both Varvara File devices keep independent open states.
- Boot clears the base RAM, devices, stack pointers and event vectors.
  The loader reports I/O errors and checks the ROM's bank range. Expansion
  banks are allocated on first use and released on exit. Untouched banks
  read as zero.
- Directory listings read one entry at a time through the seam instead of
  holding a `DIR *`, composing the same Varvara listing bytes (including the
  79K tab separator). Entry sizes are measured against the listed directory.
- The Screen device keeps upstream layering, blend tables and sprite auto
  advance. Its two layers share four bits per pixel, with 8-pixel margins.
  The composited frame uses two bits per pixel. The core retains existing
  buffers on a failed resize and requests redraws for changed pixels and
  palettes. Screen sizes are clamped to 1024.
- File reads without a prior name write report zero instead of dereferencing
  a NULL path. A missing file or exhausted stream continues to return zero
  until the guest sets its name again or starts writing.
- The upstream per-Console-event Datetime cache is elided; each DEI takes a
  fresh platform snapshot.
- `uxn_cli_args` exposes upstream's Console ARG/EOA/END argv framing, and
  `uxn_cli_frame`, `uxn_cli_button`, `uxn_cli_key` and `uxn_cli_mouse` drive
  the Screen, Controller and Mouse vectors from the module's event loop.
- The interpreter polls the platform between instruction batches so the
  foreground worker can suspend or close while a vector is running.
- The Audio device is not implemented (Varvara audio stays off the module
  surface for now); a Battery device would conflict with Datetime and is not
  implemented either.
- Reads of the `uxn-test` fixtures in `tests/host/uxn_core_test.c` must match
  the upstream `uxncli` oracle byte for byte, and the Screen fixture asserts
  hand-computed fill, pixel, sprite, blend and auto-advance results.
