+++
id = "app.uxn"
title = "Uxn application"
section = "app"
summary = "Run Varvara ROMs with the external uxn and uxncli foreground modules"
aliases = ["uxn", "uxncli", "varvara"]
keywords = "uxn varvara emulator rom stack vm console screen controller mouse file device uxncli"
packages_any = ["service_native_modules"]
agent_reference_sections = true
+++
# Uxn

The [Uxn module](https://github.com/vulcanlogic/solaros-uxn) runs Varvara 79K ROMs
on ESP32-S3 devices with PSRAM. Use `uxn` for graphical ROMs on devices with a
display or `uxncli` for console ROMs in any shell.

## Quick reference

```text
pkg install uxn
uxn /sdcard/roms/nx.uxn
pkg install uxncli
uxncli /sdcard/roms/nx.uxn
session create uxn display0 /sdcard/roms/nx.uxn
```

## Installation and launch

Install the runner from a compatible catalog with `pkg install uxn` or
`pkg install uxncli`. For manual installation, copy the built ELF to
`modules/apps/uxn.elf` or `modules/apps/uxncli.elf` on your storage volume.
Files opens `.rom` files with the graphical runner. ROM paths can be relative
to the launching shell's current directory.

The [Uxn manual](https://github.com/vulcanlogic/solaros-uxn/blob/main/doc/uxn.md)
covers screen scaling, keyboard and pointer controls, file access, and
session behavior. See the
[build instructions](https://github.com/vulcanlogic/solaros-uxn#build) to compile
either runner.
