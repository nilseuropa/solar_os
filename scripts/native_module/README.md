# Native module build support

This directory contains the shared Xtensa linker layout, RISC-V constructor
and exception-frame layout, ELF relocation/import verifier, Xtensa DWARF frame
fixup, and private C++ runtime used by independently developed modules.

The private runtime binds the firmware's versioned memory, time, libc and
thread tables. Each module localizes its private runtime symbols during its own
link. The `solar_os_espdl_port_*` entry names are retained for existing
module sources. ESP-DL-specific model allocation and unavailable partition and
crypto hooks are provided by the ESP-DL module itself.

Compatibility aliases under `modules/espdl` allow existing external module
revisions to build against firmware that has moved these common tools.
