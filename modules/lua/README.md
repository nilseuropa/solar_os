# Lua runtime

Install with `pkg install lua` on compatible SolarOS firmware with executable
PSRAM and native modules. Artifacts are available for ESP32-S3, ESP32-P4 and
ESP32-S31. Run `lua` for the REPL or `lua SCRIPT.lua [ARG...]` for a
script. Playground uses the installed interpreter for Lua applications.
Install Jet separately to run Boing.

The package contains the Lua VM, console, and Playground bindings for graphics,
keyboard input, timing, tones, synthesis, and Jet scenes. The firmware-selected
Lua runtime provides the full scripting API.

Build the package with the MCU toolchain on PATH. The default is ESP32-S3;
pass `-DIDF_TARGET=esp32p4` or `-DIDF_TARGET=esp32s31` for RISC-V.

```sh
cmake -S modules/lua -B /tmp/solaros-lua
cmake --build /tmp/solaros-lua --target elf
```

The build validates `lua.app.elf` with SolarOS's ELF validator. Lua sources
are shared with the built-in interpreter. The application uses only SolarOS
public service tables and does not use a board's firmware build products.
