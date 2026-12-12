# Uxn core provenance

SolarOS vendors the Uxn console core from:

- Project: Uxn (Uxncli, the Varvara 79K console emulator)
- Upstream: https://git.sr.ht/~rabbits/uxn
- Retrieved: 2026-12-13
- License: © 2021-2026 Devine Lu Linvega, Andrew Alderwick, Andrew Richards,
  Eiríkr Åsheim, Sigrid Solveig Haflínudóttir. The notice at the top of
  `uxn_core.h` is the upstream license.

`uxn_core.h` carries the upstream interpreter, device dispatch tables and the
System, Console, File and Datetime devices of upstream `uxncli.c` unmodified
in behavior. The local changes are:

- `main()` moved to the integrating module (`modules/uxn/main/main.c`).
- stdio, dirent and time calls are routed through the `uxn_platform.h` seam;
  a port implements that seam and includes `uxn_core.h` from exactly one
  translation unit. Stateful File-device calls carry the device id (0 or 1)
  so both Varvara File devices keep independent open states.
- `system_boot` additionally clears RAM, devices, stacks and the Console
  vector so a module can boot a fresh guest repeatedly.
- Directory listings read one entry at a time through the seam instead of
  holding a `DIR *`, composing the same Varvara listing bytes (including the
  79K tab separator). Entry sizes are measured against the listed directory.
- File reads without a prior name write report zero instead of dereferencing
  a NULL path.
- The upstream per-Console-event Datetime cache is elided; each DEI takes a
  fresh platform snapshot.
- `uxn_cli_args` exposes upstream's Console ARG/EOA/END argv framing.
- Reads of the `uxn-test` fixtures in `tests/host/uxn_core_test.c` must match
  the upstream `uxncli` oracle byte for byte.
