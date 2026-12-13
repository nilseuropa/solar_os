+++
id = "qemu"
title = "Running SolarOS in QEMU"
section = "build"
summary = "Build and launch the qemu_esp32s3 boards in Espressif's QEMU, with native input, host storage, audio output, and networking"
aliases = ["emulator", "qemu_esp32s3", "qemu_esp32s3_mono", "qemu_esp32s3_mono_120x32", "qemu_esp32s3_rgb"]
keywords = "headless hidden qmp screenshot automation qemu emulator virtual esp32s3 qemu_esp32s3 qemu_esp32s3_mono qemu_esp32s3_rgb monochrome color zoom open_eth esp_rgb sdl uart keyboard audio playback host storage"
packages_any = []
+++
# Running SolarOS in QEMU

Build SolarOS for Espressif's QEMU with one of these targets:

| Target | PlatformIO env | What you get |
| --- | --- | --- |
| `qemu_esp32s3` | `qemu_esp32s3` | Headless: the shell on UART0, exposed as a host serial device, host storage, and audio output. |
| `qemu_esp32s3_mono` | `qemu_esp32s3_mono` | A 300x400 black-and-white, 1bpp display. Default desktop window: 600x800. |
| `qemu_esp32s3_mono_120x32` | `qemu_esp32s3_mono_120x32` | Temporary small-screen test target with a 120x32 black-and-white, 1bpp display. Default desktop window: 480x128. |
| `qemu_esp32s3_rgb` | `qemu_esp32s3_rgb` | A 480x320 RGB565 color display with indexed and monochrome graphics support. Default desktop window: 960x640. |

The graphical targets include native keyboard, touch or relative mouse input,
host storage, audio output, networking, and a separate UART0 console.

## Build and run

From the root of the SolarOS checkout, start the color display target:

```sh
pio run -e qemu_esp32s3_rgb -t qemu
```

For the headless target:

```sh
pio run -e qemu_esp32s3 -t qemu
```

For the monochrome display:

```sh
pio run -e qemu_esp32s3_mono -t qemu
```

The `qemu` target builds the firmware, prepares a 16 MB virtual flash image,
and launches the emulator. Native input, host-directory storage, and audio use a cached
QEMU extension built from pinned Espressif source on Linux and macOS.
PlatformIO keeps the emulator in its `tool-solaros-qemu` package and reuses it
on later runs. A headless target with host storage and audio disabled can use the prebuilt
Espressif tool instead. Prebuilt tools are available for Linux and macOS on
x86-64 and ARM64, and Windows on x86-64. Use WSL on Windows for the extended
emulator, or configure an executable built with the SolarOS extensions.

On Linux and macOS, UART0 is a host pseudo-terminal (PTY) on all QEMU targets.
The launcher prints its stable path, `.pio/build/<env>/uart0`, which points
to the allocated host device, such as `/dev/pts/7`. Open it in a serial terminal
or another program that uses serial ports. The launching terminal controls
QEMU's monitor independently of UART0. Type `quit` there to stop QEMU, or
`system_reset` to reboot the guest. The device link is removed when QEMU exits.

On graphical targets, type into the QEMU window to control the display shell.
Closing the display window also stops QEMU. **Ctrl+Alt+G** releases the mouse
from the window.

### Desktop zoom

The 120x32 target opens at 4x zoom. The larger graphical targets open at 2x. Set
`custom_qemu_zoom` to an integer from 1 to 4 in the target environment to
change the initial window magnification:

```ini
[env:qemu_esp32s3_mono]
custom_qemu_zoom = 2
```

Zoom changes only the desktop window. SolarOS keeps the target's native
resolution, text layout, and display scale. Touch coordinates follow the
display pixels at every zoom level. The window can also be resized manually.

### Connect to UART0

While a serial client is connected, UART0 output is saved to
`.pio/build/<env>/uart0.log`.

From a separate terminal with VT100 support, disable host software flow control
so Ctrl+S/Ctrl+Q reach SolarOS, then use PlatformIO's raw monitor:

```sh
stty -ixon -ixoff
pio device monitor -p .pio/build/qemu_esp32s3_rgb/uart0 -b 115200 --raw --eol CR --exit-char 30 --menu-char 31
```

Ctrl+^ exits that monitor; Ctrl+_ opens its menu. Other control characters,
including SolarOS's Ctrl+] app-exit key, reach the guest. Replace the environment
name with `qemu_esp32s3` for the headless target. `picocom`, `screen`, PuTTY,
and serial libraries can open the same device.

SolarOS probes terminal capabilities during boot. If you connect after boot,
type `system_reset` in the QEMU monitor while the serial terminal stays connected
so the guest can detect it. UART traffic bypasses PlatformIO's build-output
buffering; the terminal program handles rendering and keyboard input.

To bridge the emulator to a physical serial adapter on Linux, for example:

```sh
socat .pio/build/qemu_esp32s3_rgb/uart0,rawer,echo=0 /dev/ttyUSB0,rawer,echo=0,b115200
```

Use one serial client or bridge at a time. UART0 carries SolarOS's shell and boot
logs by default; configure the guest for the protocol you intend to use. The PTY
transports bytes, not electrical signals, and its baud/modem-control settings
are not propagated to a physical adapter. Set that adapter's speed in the bridge.

Native Windows uses the launching terminal for UART0; QEMU does not create PTYs
there. Use WSL for a virtual serial device. To select the original console mode
on any host, add `custom_qemu_uart0 = stdio` to the environment. In that mode,
Ctrl+A, then X exits QEMU, and Ctrl+A, then C switches to its monitor. These
shortcuts apply in the host console, independently of the graphical window.

## Run without a window

A graphical target can run with its display hidden, for scripts, tests, and
machines with no desktop. The guest still draws to its virtual panel; only the
desktop window is missing. Set these in the target's `platformio.ini`
environment, or as environment variables for one run:

| Option | Environment variable | Values |
| --- | --- | --- |
| `custom_qemu_display` | `SOLAROS_QEMU_DISPLAY` | `window` (default) or `hidden` |
| `custom_qemu_control` | `SOLAROS_QEMU_CONTROL` | `none` (default) or `qmp` |

```sh
SOLAROS_QEMU_DISPLAY=hidden SOLAROS_QEMU_CONTROL=qmp pio run -e qemu_esp32s3_rgb -t qemu
```

`qmp` opens QEMU's machine protocol on the Unix socket
`.pio/build/<env>/qmp`, in place of the monitor in the launching terminal, so
the emulator needs no terminal and can run in the background. A program
connects, sends `{"execute": "qmp_capabilities"}`, and then controls the
virtual board:

| QMP command | Use |
| --- | --- |
| `screendump` with `filename` | Save the display as a PPM image. |
| `send-key` with `keys` | Press keys on the display, as if typed in the window. |
| `input-send-event` | Send touch or mouse events. |
| `system_reset` | Reboot the guest. |
| `quit` | Stop QEMU. |

UART0 stays on `.pio/build/<env>/uart0`, so a script can run shell commands
there and read their output while it drives the display through QMP.

Use `hidden`, not a target without a display, to test graphical applications.
The virtual panel is copied to the host when the display refreshes, and the
guest waits for that copy; the hidden display keeps refreshing with no window.
The control socket requires Linux, macOS, or WSL. A Unix socket path holds at
most 107 bytes on Linux and 103 on macOS, which a deeply nested checkout can
exceed, so QEMU opens the socket by its name in the build directory it runs
in. A client in such a checkout connects from that directory with the relative
path `qmp`.

## Host directory storage

On Linux and macOS, all QEMU targets expose the checkout's `qemu-storage` directory
at `/host` in SolarOS. The launcher creates the directory when needed and prints
the host path. It is outside `.pio`, so cleaning or rebuilding firmware does not
remove its files. Files saved under `/host` update the host directory directly;
host edits are visible when the guest reopens or refreshes them.

```text
ls /host
cd /host
python /host/demo.py
```

To share another folder, set its path in the target's `platformio.ini` environment:

```ini
custom_qemu_storage = /path/to/shared-folder
```

Relative paths are resolved from the checkout root. The mount supports files,
directories, seek, append, truncation, timestamps, rename, and filesystem usage.
The Files app lists `/host` among the available mounts. The guest's internal
flash remains a separate filesystem.

Only the selected directory tree is exposed. Symlinks inside it are not followed, and
parent traversal outside the mount is rejected. Existing SolarOS and host tools
can read and modify the same files; finish a save before opening its result in
the other system.

Set `custom_qemu_storage = none` to disable the share. Native Windows disables
it by default; use WSL or a supplied extended emulator for host storage.
`disk mount host` and `disk umount /host` control the guest mount. Unmounting
refuses open files, directories, and disk images using the share. Host directories
are not block devices and cannot be formatted with `disk format`.

## Audio output

On Linux and macOS, all QEMU targets play audio through the host's default output
using SDL. SolarOS registers `audio0` with the playback stream `audio0.playback`.
The existing audio player, tones, and Python/Lua audio APIs use it automatically.
For example, in the SolarOS shell:

```text
audio devices
audio level 40
audio tone 440 500
aplay /host/song.wav
```

The device accepts 48 kHz, 16-bit PCM, with one or two channels. Mono samples
play on both speakers; the audio player converts supported source rates to the
device's native rate. Global volume and `audio mute` control playback. There is
no microphone or audio capture device.

Set `custom_qemu_audio` in the target's `platformio.ini` environment to choose
the host backend:

| Value | Behavior |
| --- | --- |
| `sdl` | Play through the host output; default on Linux and macOS. |
| `wav:qemu-output.wav` | Save playback to a host WAV file instead of playing it. Relative paths start at the checkout root. Quit QEMU to finalize the file. Each launch replaces it. |
| `none` | Keep the virtual audio device available and consume playback silently. |
| `off` | Disable the audio device; default on native Windows. |

WSL or a supplied emulator with the SolarOS extensions is required for audio
on Windows. The SDL backend follows the host's SDL audio configuration.

## Host dependencies

Targets using native input, host storage, or audio need a C compiler, Git, pkg-config,
and development libraries to build their emulator extension once. On Ubuntu or Debian:

```sh
sudo apt-get install build-essential git python3-venv pkg-config libglib2.0-dev libpixman-1-dev libsdl2-dev libslirp-dev libgcrypt20-dev
```

On macOS:

```sh
brew install pkg-config libgcrypt glib pixman sdl2 libslirp
```

### Tool versions

| Part | Version |
| --- | --- |
| QEMU | Espressif `esp-develop-9.2.2-20261109` |
| ESP-IDF | 5.5.5 (PlatformIO `framework-espidf`) |
| esptool | 5.4.0 |

### Build without launching

Omit `-t qemu` to compile the firmware without starting the emulator:

```sh
pio run -e qemu_esp32s3_rgb
```

### Virtual flash

Each environment keeps its flash image at `.pio/build/<env>/flash_image.bin`.
Rerunning the same build preserves settings and files written by the guest.
When any flash input changes, the launcher creates a fresh image. Cleaning
the build directory also removes the virtual flash and its contents.

## Native input

Each graphical target attaches the `qemu-input` device as `input0`. QEMU window
input reaches SolarOS through a memory-mapped event queue, independently of
all UART peripherals. The input service exposes three sources:

- `qemu-keyboard`: physical USB HID usages, modifiers, and key press/release.
  SolarOS applies its keyboard layout and repeat settings.
- `qemu-touch`: absolute, single-contact touch with display coordinates.
- `qemu-mouse`: relative movement, buttons, and wheel events.

Mouse-wheel ticks are Z-axis deltas on the active pointer source, which
advertises scroll capability. They are not translated into keyboard keys.
Losing window focus releases held keys and buttons. Queue overflow also
resets input state so a dropped release cannot leave a key or button held.

The default pointer mode is touch: click or drag in the window to touch the
virtual display. For a relative mouse, add this to `[env:qemu_esp32s3_rgb]`
in `platformio.ini`:

```ini
custom_qemu_pointer = mouse
```

To switch modes while running, use `info mice` in the QEMU monitor to find the
`SolarOS touch` and `SolarOS mouse` indices, and select one with `mouse_set INDEX`.
Ctrl+Alt+G releases a grabbed relative mouse.

`input status` and `input test qemu-keyboard`, `input test qemu-touch`, or
`input test qemu-mouse` inspect the sources from the UART0 console.

For an externally built emulator, set `custom_qemu_executable = /path/to/qemu-system-xtensa`
in the target environment. It must include `tools/qemu-xtensa/solar-input.patch`
and the accompanying device sources and shared protocol headers.

## Network

QEMU's ESP32-S3 machine has no Wi-Fi model, but an OpenCores Ethernet card.
On graphical targets the `qemu-eth` driver (`eth0`) brings it up with DHCP from
QEMU's user network (`-nic user,model=open_eth`, no setup on the host). While it
has an address, SolarOS reports it as a connected Wi-Fi station with the SSID
`qemu-eth`, so `curl`, `ntp`, web, SSH, and Python networking work unchanged.

Run `ntp` once after boot to set the clock.

### Debugging the network

To record packets when launching QEMU manually, replace
`-nic user,model=open_eth` with these options:

```
-netdev user,id=n0 -net nic,model=open_eth,netdev=n0 -object filter-dump,id=f0,netdev=n0,file=net.pcap
```

Each start writes a new `net.pcap`. To print its DHCP, ARP, DNS, and NTP
packets, one line each, run from the root of your SolarOS checkout:

```
python scripts/qemu_pcap_dns.py .pio/build/qemu_esp32s3_rgb/net.pcap
```

## Limitations

- Touch input is single-contact; multi-touch is not emulated.
- Audio output only; no microphone, battery, Bluetooth, or SD card.
- The board declares the DevKitC-1 capabilities `gpio`, `i2c`, `spi`, `pwm`,
  `usb_host`, `key`, and their `expansion_*` forms, so the same services build
  and boot as on hardware. QEMU's ESP32-S3 machine has no device behind them:
  GPIO inputs read 0 and writes do nothing, and I2C, SPI, PWM (LEDC), I2S, and
  USB host have no peripheral to talk to. Sources: Espressif's
  [QEMU feature table](https://github.com/espressif/esp-toolchain-docs/blob/main/qemu/README.md)
  and `hw/xtensa/esp32s3.c` in the QEMU release above.
- Monochrome targets accept 1bpp graphics. Use the RGB target for color applications.
- Wi-Fi commands (`wifi scan`, `wifi connect`) have no radio to work with; the
  network comes only from `eth0`.
- No network on `qemu_esp32s3` (headless): it has no `eth0` device.
- To stop the virtual board, use `quit` in the QEMU monitor. The headless
  target's guest `shutdown` command leaves the emulator running.
- Changes to the firmware's flash inputs recreate the virtual flash image,
  clearing files and settings stored in that image. Host-directory files persist.

## Quick reference

Run `pio run -e qemu_esp32s3_rgb -t qemu` for the color target,
`pio run -e qemu_esp32s3_mono -t qemu` for monochrome, or
`pio run -e qemu_esp32s3 -t qemu` for headless. PlatformIO builds the firmware,
prepares the emulator and flash image, and starts the virtual board. Type
directly into the QEMU window for display input; connect a serial terminal to
`.pio/build/<env>/uart0` for UART0 on Linux and macOS. Set
`SOLAROS_QEMU_DISPLAY=hidden` and `SOLAROS_QEMU_CONTROL=qmp` to run a graphical
target with no window and control it over the QMP socket `.pio/build/<env>/qmp`.
