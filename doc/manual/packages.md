+++
id = "packages"
title = "Firmware packages and flavors"
section = "build"
summary = "Choose firmware features and create custom builds"
aliases = ["flavors"]
keywords = "packages flavors groups capabilities build custom firmware pkg"
packages_any = []
+++
# Firmware Packages and Flavors

A **flavor** selects the optional services, apps, jobs, engines and expansion
drivers compiled alongside the SolarOS core.
A **group** is a convenient selection, such as `scripting` or `vision`.
A **package** supplies a particular app, job, service, or driver.
Required dependencies are included automatically; unsupported packages are
removed for the selected board.

The `hardware_shell` group selects `service.usb-host`, `service.usb-storage` and
`service.usb-serial` on boards with the `USB_HOST` capability. This provides
USB input, CDC-ACM/CP210x/CH340 serial ports, and one FAT USB flash or UFI/CBI
floppy drive at `/usb0`. Hosting
starts disabled; arrange host wiring and external 5 V peripheral power, then
run `usb mode host`. See [USB host](usb.host.md).

## Inspect the running image

```text
pkg system
board
apps
jobs
```

`pkg system` shows compiled packages. `pkg installed` lists native modules
and identifies native components included in firmware. A compiled driver is available to use, but does not mean its
hardware is attached; check `expansion devices`.

Use `pkg update` to refresh the signed native-module catalog and list installed
modules available for upgrade. `pkg upgrade` shows and confirms the upgrade
plan; `pkg upgrade ID` selects one installed module and its dependencies.
Use `pkg source` to show the current repository. See
[Native ELF modules](native-modules.md) for selecting a signed repository,
checking compatibility, and preparing active modules for upgrades.

Native packages can require exact versions of library packages and minimum
firmware service tables. `pkg install cc` installs its matching `tinycc` library
first. Installation verifies the complete dependency graph and required services
before downloading artifacts. A dependency already on storage is reused only
when its size and SHA-256 match the signed catalog. A matching compiled
component also satisfies an exact dependency. Close or unload active modules
before replacing them.

Each artifact is validated and replaced separately. If a later download fails,
successfully installed dependencies remain available and the previous requested
module is preserved. Removing a library can leave its consumers unable to run;
reinstall the consumer to restore its declared dependencies.

## Optional development tools

On supported ESP32-S3 boards with PSRAM, install the Git client and C
compiler when needed:

```text
pkg install git
pkg install cc
```

The standard `full` flavor leaves Git and TinyCC on the module catalog
to make more firmware flash available. The compiler automatically installs
its matching `tinycc` library. Custom flavors can include either tool in
firmware with `git = true` or `cc = true` under `[groups]`.
For `cc = true`, check out [solaros-tinycc](https://github.com/vulcanlogic/solaros-tinycc)
beside the firmware repository, or set `SOLAROS_TINYCC_DIR` to its location.
Built-in tools take precedence over their downloaded copies.

Python and Lua remain included in `full` on eligible boards with PSRAM.
Custom flavors can select each runtime independently. Run `pkg system`
to see which tools are compiled into the current image.

See [Git](git.md), [C development](c.md), [Python](python.md), and
[Lua](lua.md).

## Choose features

Use the [SolarOS Builder](#solaros-builder) to select a board and flavor, or
create a custom flavor below. Services are automatic when supported. These groups select additional apps,
workers, engines and drivers:

| Group | Use | Guide |
| --- | --- | --- |
| `git` | Include the Git client in firmware on ESP32-S3 boards with PSRAM. | [Git](git.md) |
| `cc` | Compile native C applications with the built-in command and TinyCC provider on ESP32-S3 boards with PSRAM. | [C development](c.md) |
| `inference_backend` | Include the ESP-DL engine in firmware; otherwise install the `espdl` library. | [Model inference](inference.md) |
| `zoo` | Browse and install model bundles. | [Zoo](apps.md#zoo) |
| `pipelines` | Include the model-upload worker for native image pipelines. Also select the desired processor. | [Image pipelines](pipelines.md) |
| `pwm` | Use native PWM outputs where supported. | [GPIO and PWM](gpio.analog.md) |
| `pca9685` | Add 16 PWM outputs over expansion I2C. | [PCA9685](servo.md#pca9685-expansion-controller) |
| `drv8830` | Control brushed DC motors over named I2C buses. | [Motor control](motor.md) |
| `gc9112` | Control a brushed DC motor through a two-input PWM H-bridge. | [Motor control](motor.md) |
| `pwm_servo` | Attach a hobby servo on a native PWM signal. | [Servo outputs](servo.md) |
| `pcnt_encoder` | Attach native A/B encoders with explicit x1/x2/x4 counting. | [Encoder counts](encoder.md) |
| `ds3231` | Add a battery-backed I2C clock and hardware alarm. | [DS3231](expansion.md#ds3231-real-time-clock) |

Media, vision and inference services are available when the target and hardware
support them. Selecting Python or Lua does not change that service set. Engines
such as ESP-DL can remain external libraries. Stored-image processing needs no
camera or display. Audio can use an expansion output on a board without a
built-in speaker.

For external hardware, select its driver group and check the board's expansion
capabilities and available pins. Built-in hardware uses fixed instances of the
same drivers. See [Expansion](expansion.md) for attachment commands and
[Boards](boards.md) for hardware limits.

## Custom build rules

Flavor files normally select groups in `packages/solar_os_packages.toml`.
Dependencies and board requirements are resolved automatically:

- A group selects a feature and its required packages. Explicitly disabling
  a required dependency is an error.
- The board's required drivers are always included. Unsupported features and
  their dependants are removed for the selected board and MCU.
- Core services and `bootstrap` are automatic and cannot be disabled by a
  flavor. Target, hardware and update-layout limits still apply.
- Categories organize the builder; select individual groups within them.
- Emulators such as Game Boy, Apple II and Commodore 64 are installed as native
  modules rather than selected as firmware groups. Check `pkg available` for
  compatible packages. See [Native ELF modules](native-modules.md) and
  [Native foreground apps](native-app.md).

The `qemu_rgb`, `qemu_eth`, `qemu_input`, `qemu_storage` and `qemu_audio` groups
provide virtual display, network, input, host-directory storage and playback
devices. They are restricted to QEMU targets; the board profiles select their
required devices automatically. Host-side options in `platformio.ini` control
the shared directory, audio backend and pointer mode. See
[Running SolarOS in QEMU](qemu.md).

Package source ownership and service internals are documented in the
[maintainer package reference](https://github.com/nilseuropa/solar_os/blob/main/doc/package-architecture.md).

## Firmware profiles

SolarOS provides four firmware profiles. `core` supplies the runtime, shell,
system ABI, package installer on supported targets, and required board hardware.
`full` adds a broad selection of services, applications and drivers. Git
and the C compiler are available as optional native downloads.
`classic` is the default profile for
classic ESP32 targets, including boards with 4 MiB flash.
`writerdeck` is the compact profile used by e-paper boards with smaller
application partitions.

`classic` includes Python, Playground, Editor, Pager, and every eligible core
service, including BLE and Telnet where supported. Its smaller selection leaves space for required board drivers and the
PSRAM cache workaround on older ESP32 revisions. ODROID-GO includes its buttons
and ADC D-pad. VGA32 includes its default PS/2 keyboard attachment.

`writerdeck` includes Python, Playground, editing, Files, Reader, Writer, Notes,
View, audio playback, recording, Web, Agent, WireGuard, and file transfer.
It includes the Jet service for Playground apps and Link messaging over ESP-NOW.
Its transfer tools include FTP/FTPD, SSH, SCP, SFTP, SFTP Sync, and Curl.
PWM audio and ADC battery monitoring are available as expansion options.
SolarWriter also includes its board-provided I2S audio and MAX17048 fuel gauge.
The screen keyboard, Bridge, DAQ, IRC, legacy gateway client/server, speech
synthesis, broad expansion-driver collections, external radio stacks, Lua,
built-in games, video playback, and RTSP are omitted. Board and target
requirements still prune unsupported features from every profile.

On ESP32-S3 boards with PSRAM, all profiles include `pkg` for installing
native modules. Native-module installation is unavailable on classic ESP32;
Python and Playground remain available on its PSRAM boards. Builds that
include the inference service can use the downloadable `espdl` library.
Custom profiles can select `inference_backend` to include the ESP-DL engine
in firmware when the [solaros-espdl checkout](https://github.com/vulcanlogic/solaros-espdl)
is available. Set `SOLAROS_ESPDL_DIR` if it is outside the sibling layout.

## Application requirements

Check these requirements when selecting a custom flavor. Built-in audio is
not required when a compatible runtime-attached device provides the input or
output.

| Feature or group | Requirements and behavior |
| --- | --- |
| `launcher` | Graphics. |
| `image_viewer` | Graphics and PSRAM for decoded images. |
| `photo` | Live JPEG viewfinder and still capture; graphics and PSRAM, with RTSP reception on Wi-Fi boards. |
| `sketch` | Graphics; accepts absolute or relative pointers when available. |
| `player` | A playback output for local WAV/MP3 files; supports saved playlists. |
| `webradio` | Wi-Fi and a playback output for HTTP(S) MP3 streams. |
| `recorder` | A capture stream; monitoring also needs a playback output. |
| `funcgen` | A playback output; includes the Synth service. |
| `agent` | Wi-Fi and PSRAM. Add Python or Lua separately to run scripts. See [Agent](agent.md). |
| `synth` | A playback output; needed by native apps that use synthesized audio. |
| `inmp441` | Includes the INMP441 and ICS-43432 I2S microphone drivers. See [I2S microphones](expansion.reference.md#inmp441-and-ics-43432-i2s-microphones). |

## SolarOS Builder

Use the host-side `os_builder` to create or modify a selection, build it, and
flash it without editing TOML by hand:

```sh
python3 scripts/os_builder.py
```

The builder starts with board selection and then asks for the update layout.
The board establishes the MCU target, capabilities, flash and PSRAM limits, and
the drivers that must be included. The layout establishes the application-image
limit: 8 MiB and 16 MiB targets can keep two images for OTA updates or use one
larger image for serial updates. A 4 MiB target has one fixed serial-update
layout. Internal filesystem size follows the layout and is not a user setting.
Flavors remain portable because neither the board nor the layout is stored in
the flavor TOML.

The main screen contains selectable groups under collapsible category headings.
The same group names are used in the TOML file. Categories are headings only,
and services and internal packages are never listed as choices. The resolver
adds dependencies automatically. `[!]` marks a group required by the selected
board, `[+]` marks a group whose feature is already present through another
selection, and `[-]` marks a group that the board cannot support.

Each group shows its marginal estimated contribution to the current image.
The detail line separates the group's own contribution from additional
automatic support. Shared objects and components are counted once, so the
number can change with the surrounding selections. Before the first build, the
top bar compares the estimated image with the selected layout's image limit.

When available, estimates use text and initialized-data sizes from cached
PlatformIO objects and the ESP-IDF component archives declared by package
requirements. Otherwise, the builder identifies that it is using a source-size
fallback. A specific board, layout, and cached build can be selected from the
command line:

```sh
python3 scripts/os_builder.py \
  --input flavors/writerdeck.toml \
  --output flavors/my-flavor.toml \
  --board solar_term \
  --layout ota
```

Press `b` to build the current selection. The builder writes a private working
flavor under `.pio/os_builder/`; it does not overwrite the selected input or
the output flavor. During the build it shows a progress bar and the current
compiler stage. A successful build replaces the total estimate with the exact
`firmware.bin` size and recalibrates marginal group estimates from that board's
artifacts. Change groups and press `b` again to iterate.

Press `f` to flash. Flashing is enabled only after a successful build whose
board, layout, and groups still match the current screen. Any selection change
makes the build stale until it is rebuilt. The upload has its own progress bar
and confirmation; `--upload-port` can select a serial device explicitly.
Build and flash failures open a concise error view, with `a` toggling the full
output. Complete logs are replaced on each operation at
`.pio/os_builder/build.log` and `.pio/os_builder/flash.log`. Press `s` whenever
you want to save the portable group selection as TOML; saving does not end the
build/flash loop.

## Custom Flavor Example

This flavor selects only the user-facing HTTP client group. The generator adds
the internal HTTP transport and other dependencies automatically:

```toml
[flavor]
name = "curl-only"
description = "Bootstrap plus the HTTP client app."

[groups]
http_client = true
```

An optional `[packages]` table can override
individual internal packages. The builder does not expose that table as
another selection layer.

Use `pkg system` on the device to inspect the resolved firmware package list.
Use `pkg` without arguments to browse signed native modules in the package
manager.

## Quick reference

Select a board, an update layout, and then granular groups. Build to replace the
total estimate with a measured image size; adjust, rebuild, and flash when it
fits. A flavor stores only portable groups. The board supplies required hardware
drivers and removes unsupported groups, while the layout defines the image
limit. Internal packages and services are resolved automatically. Use
`pkg system` on-device to inspect the resolved firmware.
