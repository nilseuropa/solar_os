# Uxn and Uxncli foreground apps

External SolarOS apps using the vendored Uxn console core (`uxn_core.h`), the upstream Varvara 79K interpreter with its System, Console, File, Datetime, Screen, Controller and Mouse devices. The original license notice is at the top of `main/vendor/uxn/uxn_core.h`, and the provenance and local-change list is in `main/vendor/uxn/README.solaros.md`. No ROM images are bundled.

Two runners are built from one source through separate manifests:

- `module.toml` builds the `uxn` graphical runner (`UXN_CLI_MODE` undefined). It requires `psram` and `display` capabilities, opens the Screen device, routes keyboard text to Controller with modifier chords in the button byte, and receives absolute pointer events through Mouse. It declares the `.rom` file extension association.
- `uxncli.module.toml` builds the `uxncli` console runner (`UXN_CLI_MODE = 1`). It requires only `psram`, has no Screen device, and writes Console output to the shell's byte stream, so it works from UART, USB CDC, and Telnet shells.

## Build

Build with the shared component builder:

```sh
python3 scripts/build_native_component.py --manifest modules/uxn/module.toml --target esp32s3 --mode external --output build
python3 scripts/build_native_component.py --manifest modules/uxn/uxncli.module.toml --target esp32s3 --mode external --output build
```

Artifacts: `build/solaros_native_uxn.app.elf` and `build/solaros_native_uxncli.app.elf`. Install from a compatible catalog with `pkg install uxn` and `pkg install uxncli`, or copy the artifacts to `modules/apps/uxn.elf` and `modules/apps/uxncli.elf` in the preferred storage volume. Launch from a display shell:

```text
uxn /sdcard/roms/nx.uxn
```

You can also use `session create uxn display0 /sdcard/roms/nx.uxn` or `load /sdcard/uxn.app.elf /sdcard/roms/nx.uxn`. The console runner launches the same way from any shell: `uxncli /sdcard/roms/nx.uxn`.

Files opens `.rom` files through the installed `uxn` app's file association.

## Devices

The core implements the Varvara devices that upstream `uxncli.c` and `uxn2.c` provide: System, Console, File (ports 0xa0 and 0xb0 with independent open states), Datetime, Screen, Controller, and Mouse. The Audio device and a Battery device are not implemented. File paths resolve against the launching shell's current directory, and directory listings follow the upstream 79K layout.

Keyboard text reaches the Controller device with Enter delivered as carriage return. Modifier chords occupy the button byte as Ctrl `0x01`, Alt `0x02`, Shift `0x04`, and Home `0x08`; bare modifier presses and releases are also delivered. The graphical runner reports the host display size at boot, presents the ROM's requested screen centered and unscaled with sizes clamped to 1024, and delivers absolute pointer moves and buttons through the Mouse device.

A ROM exits by setting `System/state`; the session then returns to the terminal.

See the [Uxn application manual page](../../doc/manual/app.uxn.md) and the [foreground app contract](../../doc/manual/native-app.md).
