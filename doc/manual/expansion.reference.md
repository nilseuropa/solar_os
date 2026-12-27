+++
id = "expansion.reference"
title = "Expansion hardware reference"
section = "hardware"
summary = "Resource rules, workflows, drivers, bindings, and wiring examples"
aliases = ["hardware.expansion"]
keywords = "expansion ports gpio adc pwm ledc audio pcm1808 buses i2c spi uart midi wiring displays neopixel ws2812 rgb led strip"
packages_any = []
+++
# Expansion Ports

SolarOS treats an expansion port as a board-described collection of resources,
not as one fixed connector standard. A board may expose individual GPIO pins,
named I2C, SPI, UART, or MIDI buses, or free pins that can be routed to an approved
spare peripheral host at runtime.

Use `expansion layout` for the physical connector arrangement, and use
`expansion status` and `gpio list` on the running device for the authoritative
resource view. The layout overlays live pin policy and claims; the available
resources depend on the board and the compiled firmware flavor. Boards with
multiple named headers can be filtered, for example with `expansion layout J1`.

## Resource Model

| Term | Meaning | Ownership and lifetime |
| --- | --- | --- |
| Connector pin | A signal physically present on an expansion header or breakout. Physical presence does not make a pin safe for runtime control. | Described by the board profile. |
| Runtime GPIO | A connector pin approved for direct `gpio` and 1-Wire use, and for `adc` or `pwm` where the board tables allow it. | Claimed while a service or attached device uses it. |
| Board-defined bus | A named bus with board-defined wiring, such as `i2c0` or `spi0`. | Registered at boot and cannot be removed. Buses with releasable signals can be detached and reattached. |
| Runtime bus | A named bus routed onto approved free pins and a spare hardware host. | It can be removed when idle. UART controller and pin claims follow attach/detach; other bus signals remain claimed for the descriptor lifetime. |
| Expansion driver | Code that knows how to initialize and operate a supported external device. | Listed by `expansion drivers`; availability is package- and capability-filtered. |
| Attached device | A named driver instance bound to buses, addresses, chip-selects, or GPIO roles. | Acquires resource leases on attach and releases them on detach. |

Board pin policy has three levels:

| Policy | Direct GPIO | Runtime bus routing | Typical use |
| --- | --- | --- | --- |
| Free | Yes | Yes | Uncommitted expansion pin. |
| Releasable | Yes, after its current owner releases it. | Yes, after its current owner releases it. | UART or another default board role. |
| Fixed | No | No | Boot straps, flash/PSRAM, display, storage, USB, controls, or other board hardware. |

This policy is separate from physical connector membership. For example, a
strapping pin may appear on a header and in the physical connector description
while remaining blocked from runtime use.

## Board Resources

### GPIO, ADC, and PWM

| Board | Physical expansion signals | Runtime GPIO and PWM | Runtime ADC | Connector restrictions |
| --- | --- | --- | --- | --- |
| SolarTerm (Waveshare ESP32-S3-RLCD-4.2) | GPIO0-GPIO3, GPIO13, GPIO14, GPIO17-GPIO20, GPIO43, GPIO44 | GPIO1-GPIO3, GPIO17 | GPIO1-GPIO3, GPIO17 | GPIO0 is BOOT; GPIO13/GPIO14 are I2C; GPIO18 is KEY; GPIO19/GPIO20 are native USB; GPIO43/GPIO44 belong to `uart0` by default. |
| ESP32-S3 Display 4.0-inch (FNK0104S) | GPIO2, GPIO3, GPIO14-GPIO16, GPIO21, GPIO43, GPIO44 | GPIO2, GPIO3, GPIO14, GPIO21 | GPIO2, GPIO3, GPIO14 | GPIO15/GPIO16 are shared I2C; GPIO43/GPIO44 belong to `uart0`; GPIO4 is fixed audio MCLK, not a connector GPIO. |
| ES3C28P 2.8-inch ESP32-S3 Touch Display | GPIO2, GPIO3, GPIO14-GPIO16, GPIO21, GPIO43, GPIO44 | GPIO2, GPIO3, GPIO14, GPIO21 | GPIO2, GPIO3, GPIO14 | GPIO15/GPIO16 are shared by touch, audio control, and the I2C connector; GPIO17/GPIO18 belong to touch; GPIO43/GPIO44 belong to `uart0`. |
| ES3N28P 2.8-inch ESP32-S3 Display | GPIO2, GPIO3, GPIO14-GPIO16, GPIO21, GPIO43, GPIO44 | GPIO2, GPIO3, GPIO14, GPIO21 | GPIO2, GPIO3, GPIO14 | GPIO15/GPIO16 are shared I2C; GPIO43/GPIO44 belong to `uart0`; GPIO17/GPIO18 are reserved for the unpopulated touch footprint. |
| Elecrow CrowPanel ESP32-S3 4.2-inch E-paper | GPIO3, GPIO8, GPIO9, GPIO14-GPIO21, GPIO38 | GPIO8, GPIO9, GPIO14-GPIO21, GPIO38 | GPIO8, GPIO9, GPIO14-GPIO20 | GPIO3 is physically exposed but blocked as a strapping pin. |
| Elecrow CrowPanel ESP32-S3 5.79-inch E-paper | GPIO3, GPIO8, GPIO9, GPIO14-GPIO21, GPIO38 | GPIO8, GPIO9, GPIO14-GPIO21, GPIO38 | GPIO8, GPIO9, GPIO14-GPIO20 | GPIO3 is physically exposed but blocked as a strapping pin. |
| SolarWriter | GPIO3, GPIO8, GPIO9, GPIO14-GPIO21, GPIO38 | None | None | GPIO8/9 are shared fuel-gauge/RTC I2C, GPIO14–17 are shared audio, GPIO21 enables DAC/amp power, GPIO18/19/20/38 are reserved for USB host wiring, and GPIO3 is a strapping pin. |
| Waveshare ESP32-S3-ePaper-3.97 | GPIO41-GPIO44 on the I2C/UART pads | None | None | GPIO41/GPIO42 belong to shared `i2c0`; GPIO43/GPIO44 belong to `uart0`. The board exposes no unmanaged general-purpose signal. |
| Pi0cket CL-32 | GPIO1-GPIO4, GPIO8, GPIO15-GPIO21, GPIO35-GPIO44, GPIO46-GPIO48 | GPIO4, GPIO8, GPIO15-GPIO18, GPIO21, GPIO38-GPIO42, GPIO47, GPIO48 | GPIO4, GPIO8, GPIO15-GPIO18 | GPIO1/GPIO2 are shared I2C; GPIO3 is the shared peripheral interrupt; GPIO19/GPIO20 are USB; GPIO35-GPIO37 are Octal PSRAM; GPIO43/GPIO44 belong to `uart0`; GPIO46 is an input-only strapping signal. EX1 uses a proprietary M.2 pinout. |
| T-LoRa-Pager | GPIO2, GPIO3, GPIO9, GPIO33-GPIO35, GPIO43, GPIO44, and CE on XL9555 P1.1 (`gpiox0:9`) | GPIO9 | GPIO9 | GPIO2/GPIO3 are shared I2C; GPIO33-GPIO35 are shared SPI; GPIO43/GPIO44 belong to releasable `uart0`; CE is an expanded digital control line, not ESP32 GPIO9. |
| T-Deck Plus | GPIO43 and GPIO44 on Grove | GPIO43 and GPIO44 as GPIO after detaching `uart0` | None | Grove shares both signals with the onboard GNSS receiver. An external transmitter needs suitable electrical isolation from GNSS TX. |
| T-Deck Max | None; the declared pin map contains internal peripheral wiring only | None | None | Every declared ESP32 pin belongs to fixed display, input, storage, radio, GNSS, battery, audio, frontlight, keyboard-backlight, or bus resources. The board has no general-purpose expansion connector. |
| ThinkNode M9 | None; the declared connector view contains internal peripheral wiring only | None | None | The board has no general-purpose expansion connector. All declared ESP32 pins belong to fixed display, input, storage, radio, GNSS, RTC, battery, buzzer, power, or bus resources. |
| ESP32-S3-DevKitC-1-N16R8 | ESP32-S3 signals broken out on the DevKitC headers | GPIO1, GPIO2, GPIO4-GPIO7, GPIO10, GPIO14-GPIO18, GPIO21, GPIO39-GPIO42, GPIO47 | GPIO1, GPIO2, GPIO4-GPIO7, GPIO10, GPIO14-GPIO18 | GPIO0 is BOOT/KEY; GPIO3/GPIO45/GPIO46 are other strapping pins; GPIO19/GPIO20 are native USB; GPIO35-GPIO37 are Octal PSRAM; GPIO38/GPIO48 are reserved for either RGB LED revision; GPIO43/GPIO44 are `uart0`. |
| GOOUUU ESP32-S3CAM | ESP32-S3 signals broken out on the 2x20 side headers | GPIO1-GPIO3, GPIO14, GPIO21, GPIO41, GPIO42, GPIO45-GPIO47 | GPIO1-GPIO3, GPIO14 | GPIO2 may carry an onboard LED load; GPIO3/GPIO46 share switch/shutter signals; GPIO3/GPIO45/GPIO46 are usable at runtime but external wiring must preserve their reset strapping levels. GPIO0 is BOOT/KEY; GPIO4-GPIO13 and GPIO15-GPIO18 belong to the camera; GPIO19/GPIO20 are native USB; GPIO35-GPIO37 are Octal PSRAM; GPIO38-GPIO40 are SDMMC; GPIO43/GPIO44 are `uart0`; GPIO48 drives the onboard WS2812. |
| Waveshare ESP32-S3-CAM-OVxxxx V1.1 | GPIO7/GPIO8 on J6 and GPIO43/GPIO44 on J11 | None | None | J6 exposes shared I2C. J11 shares the SDMMC CMD and D0 lines. The camera, audio, USB, and optional LCD connector each have dedicated pins. |
| Seeed Studio XIAO Robot Board V1.0 | Servo, encoder, I2C, UART, and RGB connectors | GPIO1, GPIO4, GPIO7–GPIO9, GPIO13, GPIO40–GPIO44 after detachment | None | IIC1 and IIC2 share GPIO5/GPIO6 with the IMU. GPIO39 is available through the PWM service for manual heater control. |
| ESP32-S3 DevKitC-1 E-paper Workbench | ESP32-S3 signals broken out on the DevKitC headers | GPIO6, GPIO7, GPIO14, GPIO18, GPIO21, GPIO39-GPIO42, GPIO47 | GPIO6, GPIO7, GPIO14, GPIO18 | GPIO1/GPIO2/GPIO4/GPIO5 belong to the fixed storage SPI bus; GPIO10/GPIO15-GPIO17 belong to the fixed e-paper display; the remaining DevKitC restrictions are unchanged. |
| Waveshare ESP32-S3-SIM7670G-4G V2.0 | GPIO0-GPIO21, GPIO39-GPIO46 on the P2/P3 headers | GPIO2, GPIO3, GPIO7-GPIO14, GPIO39-GPIO42 | GPIO2, GPIO3, GPIO7-GPIO14 | Use CAM OFF. GPIO0 is BOOT/KEY; GPIO1 is the battery ADC divider; GPIO4-GPIO6 are SDMMC; GPIO15/GPIO16 are shared I2C; GPIO17/GPIO18 are the modem UART; GPIO19/GPIO20 are USB; GPIO21 is modem power control; GPIO43/GPIO44 are `uart0`; GPIO45/GPIO46 are strapping pins. |
| ODROID-GO | External IO GPIO4 and GPIO15 | GPIO4, GPIO15 | None | Both pins are also the allowed external chip-select slots on the shared VSPI bus. |
| ESP32-WROVER v3.0 | GPIO0-GPIO5, GPIO12-GPIO15, GPIO18, GPIO19, GPIO21-GPIO23, GPIO25-GPIO27, GPIO32-GPIO36, GPIO39 | GPIO4, GPIO5, GPIO13, GPIO18, GPIO19, GPIO21-GPIO23, GPIO26, GPIO27, GPIO32-GPIO36, GPIO39; PWM excludes input-only GPIO34-GPIO36 and GPIO39 | GPIO32-GPIO36, GPIO39 | GPIO0 is BOOT/KEY; GPIO1/GPIO3 are CH340 `uart0`; GPIO2/GPIO14/GPIO15 are SDMMC; GPIO25 is PAL; GPIO5 is a strapping pin; GPIO34-GPIO36/GPIO39 are input-only. |
| TTGO VGA32 v1.4 | GPIO2, GPIO12-GPIO14, GPIO34, GPIO39 | GPIO34, GPIO39 | GPIO34, GPIO39 | GPIO34/GPIO39 are input-only. GPIO2/GPIO12-GPIO14 belong to the onboard v1.4 microSD interface; GPIO25 audio, VGA, and PS/2 signals are fixed board resources. |

Power and ground pins are physical wiring resources and are not managed by the
SolarOS pin-claim system. Check the board schematic and the external module's
voltage and current requirements before connecting it.

### Named and Runtime Buses

| Board | Board-defined buses | Runtime-routable buses | Notes |
| --- | --- | --- | --- |
| SolarTerm (Waveshare ESP32-S3-RLCD-4.2) | `i2c0`: SDA GPIO13, SCL GPIO14; `spi0`: SCK GPIO11, MOSI GPIO12, CS GPIO40; `uart0`: TX GPIO43, RX GPIO44 | I2C on `i2c1`, SPI on `spi3`, UART on `uart1`/`uart2`, or 1-Wire, using approved free pins | `spi0` is the fixed internal display bus; its pins are not expansion pins. |
| ESP32-S3 Display 4.0-inch (FNK0104S) | `i2c0`: SDA GPIO16, SCL GPIO15; `spi0`: SCK GPIO12, MOSI GPIO11, CS GPIO10; `uart0`: TX GPIO43, RX GPIO44 | I2C on `i2c1`, SPI on `spi3`, UART on `uart1`/`uart2`, I2S on `i2s1`, or 1-Wire, using approved free pins | The I2C connector shares `i2c0` with touch and audio control. `spi0` is the fixed internal LCD bus. |
| ES3C28P 2.8-inch ESP32-S3 Touch Display | `i2c0`: SDA GPIO16, SCL GPIO15; `spi0`: SCK GPIO12, MISO GPIO13, MOSI GPIO11, CS GPIO10; `uart0`: TX GPIO43, RX GPIO44 | I2C on `i2c1`, SPI on `spi3`, UART on `uart1`/`uart2`, I2S on `i2s1`, or 1-Wire, using approved free pins | The I2C connector shares `i2c0` with FT6336 touch and ES8311 control. `spi0` is the fixed internal LCD bus. |
| ES3N28P 2.8-inch ESP32-S3 Display | `i2c0`: SDA GPIO16, SCL GPIO15; `spi0`: SCK GPIO12, MISO GPIO13, MOSI GPIO11, CS GPIO10; `uart0`: TX GPIO43, RX GPIO44 | I2C on `i2c1`, SPI on `spi3`, UART on `uart1`/`uart2`, I2S on `i2s1`, or 1-Wire, using approved free pins | The I2C connector shares `i2c0` with ES8311 control. `spi0` is the fixed internal LCD bus. |
| Elecrow CrowPanel ESP32-S3 4.2-inch E-paper | `spi0`: SCK GPIO12, MOSI GPIO11, CS GPIO45; `uart0`: TX GPIO43, RX GPIO44 | I2C on `i2c0`/`i2c1`, SPI on `spi3`, UART on `uart1`/`uart2`, or named 1-Wire, using approved free pins | `spi0` is the fixed internal SSD1683 bus. SPI3 is shared with microSD and is available for a runtime expansion bus only while the SD card is unmounted. |
| Elecrow CrowPanel ESP32-S3 5.79-inch E-paper | `spi0`: SCK GPIO12, MOSI GPIO11, CS GPIO45; `uart0`: TX GPIO43, RX GPIO44 | I2C on `i2c0`/`i2c1`, SPI on `spi3`, UART on `uart1`/`uart2`, or named 1-Wire, using approved free pins | `spi0` is the fixed internal dual-SSD1683 bus. SPI3 is shared with microSD and is available for a runtime expansion bus only while the SD card is unmounted. |
| SolarWriter | `i2c0`: SDA GPIO8, SCL GPIO9; inherited CrowPanel SPI/UART buses | Shared `i2c0` through Qwiic; SPI3 while microSD is unmounted | Fixed ICS-43432 `audio0` owns I2S1 and GPIO14–17. GPIO21 is held high from boot for DAC and shared boost power, independently of audio streams. MAX17048 `battery0` (`0x36`) and DS3231M `rtc0` (`0x68`) share `i2c0`. RTC INT/SQW is unbound. GPIO18/19/20/38 are reserved for USB host wiring. |
| Waveshare ESP32-S3-ePaper-3.97 | `i2c0`: SDA GPIO41, SCL GPIO42; `spi0`: SCK GPIO11, MOSI GPIO12, CS GPIO10; `uart0`: TX GPIO43, RX GPIO44 | External I2C devices can share `i2c0`; external UART devices can use `uart0` when the console releases it. | `spi0` is the fixed internal SSD1677 bus. All other GPIOs belong to fixed peripherals, native USB, controls, or power-management signals. |
| Pi0cket CL-32 | `i2c0`: SDA GPIO1, SCL GPIO2; `spi0`: SCK GPIO9, MISO GPIO11, MOSI GPIO10, display CS GPIO6, microSD CS GPIO7; `uart0`: TX GPIO43, RX GPIO44 | I2C on `i2c1`, SPI on `spi3`, UART on `uart1`/`uart2`, I2S on `i2s1`, or 1-Wire, using approved free pins | `cl_32`: EX1, CN1, and CN2 expose the shared `i2c0`; EX1 exposes `uart0`. The internal `core0`, display, and microSD attach automatically. `core0` supplies `keyboard0` from the AVR event FIFO and `battery0` from its voltage and power-status registers; the display and microSD share `spi0` with separate chip selects. |
| T-LoRa-Pager | `i2c0`: SDA GPIO3, SCL GPIO2; `spi0`: SCK GPIO35, MISO GPIO33, MOSI GPIO34, CS GPIO38/GPIO21/GPIO36/GPIO39/GPIO9; `uart0`: TX GPIO43, RX GPIO44; `gnss-uart`: TX GPIO12, RX GPIO4 | External devices can share `i2c0` or `spi0`; GPIO9 is the free SPI CS slot. `uart0` is releasable. | The extension header exposes the shared buses and console UART. Display, storage, radio, and NFC share `spi0`; GNSS owns its internal UART. There is no complete exposed pin set for another routed bus. |
| T-Deck Plus | `uart0`: TX GPIO43, RX GPIO44, GNSS detection at 9600/38400 baud; internal `i2c0` and `spi0` | Reuse `uart0` after `expansion detach gnss0`, or release GPIO43 and GPIO44 with `expansion bus detach uart0` | Grove shares its signals with always-on GNSS. `gnss disable gnss0` silences supported receivers before detaching. Reattach `uart0` before restoring `gnss0` if you detached the bus. An external transmitter on the same signal needs suitable electrical isolation from GNSS TX. |
| T-Deck Max | `i2c0`: SDA GPIO13, SCL GPIO14; `spi0`: SCK GPIO36, MISO GPIO47, MOSI GPIO33, CS GPIO34/GPIO48/GPIO3; `uart0`: TX GPIO43, RX GPIO44; `gnss-uart`: TX GPIO16, RX GPIO2; `modem-uart`: TX GPIO10, RX GPIO11 | None through an external connector | The e-paper, microSD, and LoRa radio share `spi0`; the keyboard, touch, battery gauge, haptic controller, audio codec, and XL9555 share `i2c0`; GNSS and LTE each use a dedicated UART. |
| ThinkNode M9 | `i2c0`: SDA GPIO20, SCL GPIO21; `i2c1`: SDA GPIO7, SCL GPIO6; `spi0`: SCK GPIO40, MISO GPIO38, MOSI GPIO47, CS GPIO16/GPIO48/GPIO39; `uart0`: TX GPIO43, RX GPIO44; `uart1`: TX GPIO3, RX GPIO2 at 115200 baud | None through an external connector | Display, storage, keyboard, RTC, battery, buzzer, and GNSS use fixed internal resources. `i2c0` is the keyboard bus and `i2c1` the peripheral bus; `uart0` is the CH340K USB console; `uart1` belongs to the GNSS receiver. The board has no general-purpose expansion connector. |
| ESP32-S3-DevKitC-1-N16R8 | `i2c0`: SDA GPIO8, SCL GPIO9; `spi0`: SCK GPIO12, MISO GPIO13, MOSI GPIO11, CS GPIO4/GPIO10/GPIO5/GPIO6/GPIO7; `uart0`: TX GPIO43, RX GPIO44 | I2C on `i2c1`, SPI on `spi3`, UART on `uart1`/`uart2`, or 1-Wire, using approved free pins | The board-defined `spi0` is the normal expansion SPI bus. |
| GOOUUU ESP32-S3CAM | `uart0`: TX GPIO43, RX GPIO44 | I2C on `i2c0`/`i2c1`, SPI on `spi2`/`spi3`, UART on `uart1`/`uart2`, I2S on `i2s1`, or 1-Wire, using approved free pins | `storage0` and `pixels0` attach automatically. Camera SIOD/SIOC remain camera-owned and are not exposed as a general I2C bus. |
| Waveshare ESP32-S3-CAM-OVxxxx V1.1 | `i2c0`: SCL GPIO7, SDA GPIO8 | External I2C devices can share `i2c0` on J6 | `camera0`, `audio0`, and `gpiox0` share I2C. `storage0` uses GPIO16, GPIO43, and GPIO44. Use USB-C for the shell. |
| Seeed Studio XIAO Robot Board V1.0 | `i2c0`: SDA GPIO5, SCL GPIO6. `uart0`: TX GPIO43, RX GPIO44 | Use `i2c0` through either IIC connector. Detach `uart0` to reuse its pins or attach a UART on another available pin pair. | `imu0` occupies I2C address `0x6a`. USB Serial/JTAG carries the primary shell. |
| ESP32-S3 DevKitC-1 E-paper Workbench | `i2c0`: SDA GPIO8, SCL GPIO9; `spi0`: SCK GPIO12, MISO GPIO13, MOSI GPIO11, CS GPIO10/GPIO6/GPIO7; `spi1`: SCK GPIO1, MISO GPIO4, MOSI GPIO2, CS GPIO5; `uart0`: TX GPIO43, RX GPIO44 | I2C on `i2c1`, UART on `uart1`/`uart2`, I2S on `i2s1`, or 1-Wire, using approved free pins | `keyboard0`, `display0`, and `storage0` attach automatically. Both SPI hosts are assigned to fixed buses. |
| Waveshare ESP32-S3-SIM7670G-4G V2.0 | `i2c0`: SDA GPIO15, SCL GPIO16; `uart0`: TX GPIO43, RX GPIO44; `modem-uart`: TX GPIO18, RX GPIO17 | SPI on `spi2`/`spi3`, UART on `uart2`, I2S on `i2s1`, or 1-Wire, using approved free pins | `storage0`, `battery0`, `pixels0`, and `modem0` attach automatically. The SIM7670 exclusively owns UART1. Runtime SPI enables attachable packet-radio drivers without treating the cellular modem as the only radio. |
| ODROID-GO | `spi0`: SCK GPIO18, MISO GPIO19, MOSI GPIO23, CS GPIO5/GPIO15/GPIO4; `uart0`: TX GPIO1, RX GPIO3 | I2C on `i2c0`/`i2c1`, UART on `uart1`/`uart2`, or named 1-Wire, using approved free pins | GPIO4/GPIO15 can form an I2C bus when unused. Those pins are also external VSPI chip-select slots and cannot be shared with I2C. VSPI is shared with onboard TFT and SD devices. |
| ESP32-WROVER v3.0 | `uart0`: TX GPIO1, RX GPIO3 | I2C, SPI on `spi2`/`spi3`, UART on `uart1`/`uart2`, or 1-Wire, using free output-capable GPIO4, GPIO5, GPIO13, GPIO18, GPIO19, GPIO21-GPIO23, GPIO26, GPIO27, GPIO32, or GPIO33 | The rear SD slot uses the dedicated one-bit SDMMC host. GPIO34-GPIO36 and GPIO39 are available only for input signals and ADC. |
| TTGO VGA32 v1.4 | `spi0`: SCK GPIO14, MISO GPIO2, MOSI GPIO12, CS GPIO13; `uart0`: TX GPIO1, RX GPIO3; `ps2kbd0`: clock GPIO33, data GPIO32; `ps2mouse0`: clock GPIO26, data GPIO27 | None | `keyboard0` attaches automatically; attach `ps2-mouse` to `ps2mouse0` only when a mouse is connected. GPIO25 is the fixed mono audio DAC output. I2S1 and the six RGB plus two sync pins are permanently reserved for VGA DMA scanout. |

I2C and SPI buses accept shared logical leases. UART, MIDI, and registered 1-Wire bus
instances are exclusive. Registered 1-Wire buses appear in expansion status
and can be addressed by name. Bus names are unique across protocols.

I2C, SPI, UART, MIDI, and 1-Wire buses can be created at runtime. Runtime hardware
buses require an unused board-approved controller or host; all signal pins must
be approved by the board's runtime pin policy. Every named UART has an explicit
attached state. Attaching reserves its controller and pins; the hardware driver
still starts lazily on the first consumer claim and stops after the final claim.
Detaching an idle UART releases the controller and pins but preserves its name
and configuration. Runtime UART descriptors may additionally be removed;
board-defined UART descriptors cannot.
The direct numeric form of the `onewire` command remains available without
creating a named expansion bus.

## Typical Workflow

Start by inspecting the live resource map and registered drivers:

```text
expansion layout
expansion status
gpio list
expansion drivers
expansion scan
```

If the device can use a board-defined bus, attach it directly. The device name
is chosen by the user and becomes the lease owner:

```text
expansion attach ssd1306 oled0 i2c=i2c0 addr=0x3c
expansion devices
display test oled0
expansion detach oled0
```

Runtime I2C and 1-Wire buses use the same lifecycle:

```text
expansion bus create i2c i2c1 port=i2c1 sda=gpio14 scl=gpio15 speed=100000
i2c scan i2c1
expansion bus remove i2c1

expansion bus create onewire onewire0 pin=gpio16
onewire scan onewire0
expansion bus remove onewire0

expansion bus create ps2 ps2kbd clock=gpio17 data=gpio18
expansion attach ps2-keyboard keyboard0 ps2=ps2kbd
input test keyboard0
expansion detach keyboard0
expansion bus remove ps2kbd

expansion bus create uart uart1 port=uart1 tx=gpio14 rx=gpio15 baud=115200
uart status uart1
uart write uart1 AT
expansion bus detach uart1
expansion bus attach uart1
expansion bus remove uart1

expansion bus create midi midi0 tx=gpio1 rx=gpio2
job start midi midi0
midi status
midi monitor
midi note-on 1 60 100
midi note-off 1 60
midi stream add 1 74
control create cutoff midi.cc.1.74 0 127
control bind cutoff parameter synth.filter.cutoff pickup=off
job start controls
job stop midi
expansion bus remove midi0
```

MIDI is a user-facing bus type with an automatically selected UART backend.
Its optional `baud=` defaults to 31250; there is no `port=` argument. The
resolved `uartN` appears in status output only to help diagnose controller
allocation. A standard DIN connection requires an optoisolated MIDI IN circuit
and a current-limited MIDI OUT driver. Never connect DIN MIDI pins directly to
ESP32 GPIOs.

An explicitly configured `midi.cc.<channel>.<controller>` scalar stream retains
the latest matching incoming CC value while the MIDI job runs. The controls job
can normalize its `0..127` range and bind it to one or more application
parameters without consuming messages from MIDI subscribers.

On the Waveshare board, `uart0` owns the releasable GPIO43/GPIO44 pair while it
is attached. From a display or other non-`uart0` shell, detach it before reusing
those pins and attach it again after the temporary bus is removed:

```text
expansion bus detach uart0
expansion bus create uart uart1 port=uart1 tx=gpio43 rx=gpio44
expansion bus remove uart1
expansion bus attach uart0
```

Detaching the port that carries the current shell fails as busy, so the shell
cannot disconnect itself accidentally.

On a board with an approved available SPI host, create a bus before attaching the
device. Creating the bus claims its controller, SCLK, MOSI, and optional MISO
immediately. Each `cs=` option declares an allowed chip-select pin but leaves it
available until a device or one-shot transfer selects it. That user claims both
the GPIO and logical chip-select slot, preventing GPIO or SPI users from driving
it concurrently:

```text
expansion bus create spi spi1 host=spi3 sclk=gpio1 mosi=gpio2 miso=gpio3 cs=gpio17
expansion attach rfm69 radio0 spi=spi1 cs=gpio17
expansion detach radio0
expansion bus remove spi1
```

On the Elecrow CrowPanel, run `disk umount` before creating the runtime SPI3 bus.
Remove that bus before using `disk mount` to make SPI3 available to microSD again.

The `spi` command addresses board-defined and runtime buses by name. This makes
the same transfer tools available for `spi0`, `spi1`, or any other registered
SPI bus:

```text
spi status
spi status spi1
spi xfer spi1 gpio17 0 1m 0x9f 0 0 0
spi read spi1 gpio17 0 1m 4 0xff
spi write spi1 gpio17 0 1m 0xaa 0x55
```

The bus name and chip-select are always explicit. Transfers temporarily claim
the selected chip-select and lease the bus, so they fail cleanly when an
attached device already owns that chip-select.

The `i2c` command also accepts a named bus. Omitting it retains the `i2c0`
shortcut used by existing scripts:

```text
i2c status i2c0
i2c scan i2c0
i2c probe i2c0 0x3c
i2c read i2c0 0x50 0x00 8
i2c write i2c0 0x50 0x00 0xaa 0x55
```

Omit `miso` or use `miso=none` for output-only peripherals. A runtime bus can
only use a host and pins approved by the board profile. It cannot take fixed
display, storage, I2C, USB, or strapping pins. A bus cannot be detached or
removed while it has device leases, and board-defined buses can never be
removed. `expansion bus detach` preserves the named descriptor and works for
every runtime bus plus board buses whose owned pins are marked releasable.
Fixed-pin board buses reject detach.

## Drivers and Bindings

Run `expansion drivers` on the device to see the exact set available for manual
attachment. The board-only `cl32-display`, `sticky-display`, and `x4pro` adapters detect the
built-in display controller at startup and are excluded from this list.

| Driver | Device | Required bindings | Result after attach |
| --- | --- | --- | --- |
| `manual` | Resource-only profile | Any valid bus, address, chip-select, GPIO, ADC, or PWM bindings | Claims resources without initializing hardware. |
| `axp2101` | AXP2101 PMIC, fuel gauge, and battery charger | `i2c=<bus> addr=0x34`; optional `input_current=<mA> charge_current=<mA> charge_voltage=<mV>` | Registers the board battery provider and `charger0`; also supplies the reusable ALDO3 control used by the Waveshare SSD1677 display. |
| `rfm69` | HopeRF RFM69W/CW packet radio | `spi=<bus> cs=<pin>`; optional `irq=<pin> reset=<pin>` | Registers a packet-radio target with PA0 power from -18 through 13 dBm. |
| `rfm69h` | HopeRF RFM69HW/HCW high-power packet radio | `spi=<bus> cs=<pin>`; optional `irq=<pin> reset=<pin>` | Registers a packet-radio target with PA_BOOST power from -2 through 20 dBm. |
| `rfm95` | HopeRF RFM95W multimode radio | `spi=<bus> cs=<pin>`; optional `irq=<pin> reset=<pin>` | Registers an FSK/GFSK/MSK/GMSK/OOK/LoRa target for the `radio` command. |
| `sx1262` | Semtech SX1262 packet radio | `spi=<bus> cs=<pin> busy=<pin>` with optional `reset=<line> irq=<pin> power=<line> ant=<line> rxen=<line> frequency=<hz> regulator=<0..1> xtal=<0..1>` | Registers a LoRa/(G)FSK packet-radio target. `power` goes high before reset. `ant` is high for transmit and `rxen` is high for reception. DIO2 drives the RF switch. The default uses a 3.0 V TCXO on DIO3. Select `xtal=1` for a passive crystal. Select `regulator=1` for modules that require the internal LDO. A line can be a GPIO or a `controller:line` reference. Sleep retains configuration. `radio state <name> standby` wakes the radio and `radio state <name> rx` enables continuous reception. |
| `lr11xx` | Semtech LR11xx packet radio (LR1110/LR1120/LR1121) | `spi=<bus> cs=<pin> busy=<pin>`; optional `reset=<pin> irq=<pin> freq=<mhz> tcxo=<mv>` | Registers a sub-GHz LoRa packet-radio target for the `radio` command. The part reports which family member it is, so one driver covers all three and the summary names the one fitted. `freq` is the board's SKU in MHz and `tcxo` its TCXO supply in millivolts, or 0 for a crystal. A board with an antenna switch also declares its DIO table as `SOLAR_OS_BOARD_LR11XX_RF_SWITCH`. GFSK, 2.4 GHz, GNSS scanning, and Wi-Fi scanning are not covered. |
| `pcd8544` | 84x48 SPI LCD | `spi=<bus> cs=<pin> dc=<pin> reset=<pin>` | Registers an auxiliary display target. |
| `pwm-backlight` | Active-high PWM backlight | `pwm=<pin> frequency=<1..40000>` in Hz | Controls the logic input of a backlight driver using `setterm backlight`. Uses the configured frequency and holds the PWM channel until detach. Other users of the shared PWM timer need the same frequency. The light turns off during suspend and sleep. |
| `stream-dlp` | Display Link Protocol byte-stream endpoint | `stream=<id> [timeout-ms=<ms>] [compressed=0\|1]` | Claims an existing exclusive duplex byte stream. |
| `spi-dlp` | Display Link Protocol SPI endpoint | `spi=<bus> cs=<pin> [ready=<pin>] [reset=<pin>] [compressed=0\|1]` | Discovers geometry and negotiates a wire pixel format. |
| `ssd1683` | SSD1683 monochrome e-paper | `spi=<bus> cs=<pin> dc=<pin> reset=<pin> busy=<pin>` with optional `power=<pin> clock=<khz> rotation=<0..3> panel=<0..4> startup-pulse=<0\|1>` | Supports auto, fast, full, and pulse refresh. Panel 0 auto-detects the 4.2-inch Elecrow revision. Panel 1 is legacy Elecrow, 2 is green-sticker Elecrow (UC8276), 3 is Waveshare V2, and 4 is Elecrow's 792x272 dual-controller panel. SSD1683 panels use Fastwave in pulse mode. `startup-pulse=1` selects pulse at attach for an explicit panel or an auto-detected UC8276. The default is native auto. |
| `uc8279` | UC8279 800x480 monochrome e-paper | `spi=<bus> cs=<pin> dc=<pin> reset=<pin> busy=<pin> panel=<1..2>`; optional `power=<pin> clock=<khz> rotation=<0..3>` | Panel 1 selects X4 Pro glass and sets its PLL; panel 2 selects X4 Classic glass and preserves the panel's programmed PLL. Both address 600 gates with the visible rows at gates 120..599 and require programmed OTP/MTP waveforms. Active-low BUSY, automatic full cleanup every 20 changed frames, and selectable partial/full refresh. Controller and panel selection are explicit; UC8279 X3 792x528 and other variants require separate profiles. |
| `ssd1680` | SSD1680 122x250 monochrome e-paper | `spi=<bus> cs=<pin> dc=<pin> reset=<pin> busy=<pin>`; optional `power=<pin> clock=<100..4000 khz> rotation=<0..3> panel=0` | Default panel 0 selects 122x250 V4-style monochrome glass with full and partial waveforms in OTP. Active-high BUSY, native auto/partial/full refresh, and full cleanup after five partial updates. Rotation 1 or 3 gives 250x122 landscape. |
| `ssd1685` | SSD1685 168x384 monochrome e-paper | `spi=<bus> cs=<pin> dc=<pin> reset=<pin> busy=<pin> panel=1`; optional `power=<pin> clock=<khz> rotation=<0..3>` | Panel 1 selects GDEY029T71H glass, including its source offset and OTP waveforms. Active-high BUSY, 10 MHz maximum SPI clock, full/partial refresh, and automatic full cleanup after five partial updates. Rotation 1 or 3 gives 384x168 landscape. |
| `uc8179` | UC8179 800x480 monochrome e-paper | `spi=<bus> cs=<pin> dc=<pin> reset=<pin> busy=<pin> panel=<1..2>`; optional `power=<pin> clock=<khz> rotation=<0..3>` | Panel 1 selects Xteink 800x480 glass with 600 addressed gates and programmed OTP waveforms. Panel 2 selects the Good Display GDEY075T7 (800x480, 480 gates in order), using its fast OTP waveform for full refreshes. Active-low BUSY, automatic full cleanup every 20 changed frames, and selectable partial/full refresh. No controller autodetection; other panel geometries and waveforms need their own profile. |
| `it8951` | IT8951 ED103TC2 1872x1404 e-paper | `spi=<bus> cs=<pin> reset=<pin> busy=<pin> power=<pin> ite_power=<pin>`; optional `clock=<100..20000>` kHz and `rotation=<0..3>` | Requires bidirectional SPI and PSRAM. Defaults to 20 MHz SPI writes and 10 MHz reads; `clock` selects writes, while reads and initial setup use at most 10 MHz. Uses the ED103TC2 profile with -1.4 V VCOM. Monochrome U8g2 plus INDEX8/INDEX2/RGB565 raster input retains 16 gray levels in four- and sixteen-level modes. Four-level grayscale output is the default; `grayscale=16` enables full fidelity and `grayscale=4` restores four-level output. `grayscale=2` uses ordered 4x4 dithering and compact 1-bit retained/pending images, saving 1971216 PSRAM bytes during asynchronous graphics. It also advertises a monochrome working-buffer preference to the shared graphics service; new apps use the compact canvas, and the image viewer avoids its RGB565 staging buffer. Reopen active apps after switching modes. `storage-bpp` and `image-bytes` report image storage separately from transfer depth. Binary images use packed 1-bit uploads. Four- and sixteen-level output use packed 4-bit uploads to preserve true white; native 2-bit input maps to levels 0,4,8,12 and is not used. Monochrome and raster presentations queue background uploads and refreshes; newer queued images coalesce, preserving disjoint raster patches. Separate changed regions upload before one refresh; dense or fragmented changes use one upload rectangle. Bulk uploads use interrupt-driven DMA in chunks of up to 4 KiB, respecting the bus limit. `refresh=auto` skips unchanged images and uses DU for binary updates and GC16 for grayscale, startup, recovery and periodic cleanup; format changes and cleanup upload the full panel. `refresh=full` always uses full-panel GC16. Mode status includes the actual SPI rates, refresh timings, area, bytes, chunks and regions. No pulse mode. |
| `ssd1677` | SSD1677 800x480 monochrome e-paper | `spi=<bus> cs=<pin> dc=<pin> reset=<gpio-or-controller-line> busy=<pin>`; optional `power=<gpio-or-controller-line> clock=<khz> rotation=<0..3> panel=<0..2>` or paired `power_i2c=<bus> power_addr=0x34` through an attached AXP2101 service | Panel 0 preserves the generic differential sequence; panel 1 selects Sticky's matching-plane full OTP refresh; panel 2 (M5Stack Paper Mono) uses the panel OTP waveform (Mode 2, previous frame in RED RAM) for normal updates. M5GFX's Quality MCU waveform (Mode 1) runs only for full cleans: the first frame, power-state frames, `refresh=full`, and in auto mode a frame that clears a large solid black area or every 50th update. The controller is reset after each clean. The panel high voltage is switched off after every update, so a sudden power cut cannot leave the rails charged. Native auto/partial/full modes and Fastwave pulse mode with per-pixel settling, adaptive cleanup, and native recovery. Native mode releases pulse buffers and its worker. Holds the PMIC attachment while using ALDO3. |
| `ssd2677` | Sticky 3D97 V2 SSD2677 800x480 monochrome e-paper | `spi=<bus> cs=<pin> dc=<pin> reset=<pin> busy=<pin>`; optional `power=<pin> clock=<100..20000 khz> rotation=<0..3> panel=<0,1>` or paired `power_i2c=<bus> power_addr=0x34` | Both panel values select the Sticky monochrome profile. `panel=1` starts in asynchronous Fastwave/pulse; `panel=0` starts in native auto. Supports shared pixel budgets, background settling, adaptive cleanup, native auto/fast/partial/full, temperature waveforms, MONO1 raster, recovery, and sleep/resume. Generic color panels are unsupported. |
| `ssd1306` | SSD1306 I2C OLED | `i2c=<bus> addr=<address>`; optional `panel=<0..7> rotation=<0..3>` | Registers an auxiliary display target with the selected panel's geometry and addressing. Defaults to 128x64, rotation 0. |
| `sh1106` | SH1106 I2C OLED | `i2c=<bus> addr=<address>`; optional `panel=<0..3> rotation=<0..3>` | Registers an auxiliary display target with panel-specific initialization and column offsets. Defaults to 128x64, rotation 0. |
| `st7305` | 400x300 or 384x168 reflective LCD | `spi=<bus> cs=<pin> dc=<pin> reset=<pin>`; optional `panel=0\|1 rotation=1\|3` | ESP32 and ESP32-S3. Panel 0 is the native 300x400 Waveshare panel; panel 1 is the native 168x384 Pi0cket CL-32 panel. Both boards register their panel as fixed `display0`. |
| `ili9341` | 320x240 color TFT | `spi=<bus> cs=<pin> dc=<pin>`; optional `reset=<pin> bl=<pin> active=0\|1 pwm=0\|1` | ESP32 and ESP32-S3; ODROID-GO registers it as fixed `display0`. |
| `ili9488` | 480x320 SPI color TFT | `spi=<bus> cs=<pin> dc=<pin>`; optional `reset`, `bl`, `power`, `active`, `pwm`, `clock`, `rotation`, `bgr`, `invert` | ESP32 and ESP32-S3. Defaults to landscape, 20 MHz and RGB666 transfers. See [ILI9488 SPI displays](ili9488.md). |
| `xpt2046` | SPI resistive touch | `spi=<bus> cs=<pin> display=<target>`; optional `irq`, `clock`, `pressure`, `swap_xy`, `invert_x`, `invert_y`, `min_x`, `max_x`, `min_y`, `max_y` | Requires MISO. Routes to a named display. Saved input calibration takes precedence over attachment bounds. See [XPT2046 resistive touch](xpt2046.md). |
| `st7796` | 480x320 color TFT | `spi=<bus> cs=<pin> dc=<pin>`; optional `reset=<pin> bl=<pin> active=0\|1 pwm=0\|1` | ESP32 and ESP32-S3; Freenove registers it as fixed `display0`. |
| `st7789` | 320x240 color TFT | `spi=<bus> cs=<pin> dc=<pin>`; optional `reset=<pin> bl=<pin> power=<pin> active=0\|1 pwm=0\|1` | ESP32-S3 driver; T-Deck Plus and the ThinkNode M9 register it as fixed `display0` with shared peripheral power and backlight control. A board with an active-low power rail sets `SOLAR_OS_BOARD_LCD_POWER_ACTIVE_LEVEL` in its manifest. |
| `st7789-i80` | ST7789 color TFT over 8-bit Intel 8080 | `cs=<pin> dc=<pin> wr=<pin> d0=<pin>` through `d7=<pin>`; optional `reset`, `bl`, `power`, `active`, `pwm`, `clock`, `rotation`, `bgr`, `invert` | ESP32-S3 driver for 240x320 glass. Default rotation 1 gives 320x240 landscape. Clock defaults to 5000 kHz (1000–20000 kHz). Optional panel power is active-high. For the backlight, `active=0` selects active-low and `pwm=1` enables dimming. |
| `gc9a01` | 240x240 round color TFT | `spi=<bus> cs=<pin> dc=<pin>`; optional `reset=<pin> bl=<pin> power=<pin> active=0\|1 pwm=0\|1 clock=<kHz> rotation=0\|1\|2\|3 bgr=0\|1 invert=0\|1` | ESP32 and ESP32-S3; 1.28-inch round panels. Defaults: 40000 kHz, rotation 0, BGR and inversion enabled. See [GC9A01 round displays](expansion.md#gc9a01-round-displays). |
| `cvbs-pal` | 384x288 or 320x200 monochrome PAL composite output | `i2s=i2s0 out=gpio25` | Classic ESP32 driver; ESP32-WROVER v3.0 registers it as fixed `display0`. |
| `qemu-mono` | QEMU virtual monochrome panel | none | ESP32-S3 under QEMU only; 300x400, 1bpp. The monochrome QEMU target registers it as fixed `display0`. |
| `qemu-rgb` | Espressif QEMU virtual RGB panel | none | ESP32-S3 under QEMU only; 480x320 RGB565, with indexed and monochrome graphics support. The color QEMU target registers it as fixed `display0`. |
| `qemu-eth` | Espressif QEMU virtual Ethernet (`open_eth`) | none | ESP32-S3 under QEMU only, with `-nic user,model=open_eth`. It gets its address over DHCP, provides a network uplink, and supplies emulated Wi-Fi status. The QEMU ESP32-S3 virtual-display target registers it as `eth0`. |
| `qemu-input` | QEMU native input | No bindings | Supplies physical HID keyboard events, absolute touch, and relative mouse/buttons/wheel from the QEMU window. Requires the SolarOS QEMU input extension. |
| `vga32` | Build-selected RGB222 VGA output | `r0=<pin> r1=<pin> g0=<pin> g1=<pin> b0=<pin> b1=<pin> hsync=<pin> vsync=<pin>` | Classic ESP32 driver; claims I2S1 and TTGO VGA32 registers it as fixed `display0`. |
| `cardkb` | M5Stack Unit CardKB | `i2c=<bus> addr=0x5f` | Polls released keys into the shared input service for shells and foreground apps. |
| `inputronic-keyboard` | Soldered Inputronic KEYBOARD (SKU 333360) | `i2c=<bus> addr=0x34 [reset=<gpio>] [irq=<gpio>]` | Polls the 8x10 matrix FIFO and publishes press/release events through the shared input service. Optional active-low reset and interrupt pins. |
| `tdeck-keyboard` | LilyGO T-Deck raw-matrix keyboard | `i2c=<bus> addr=0x55` | Polls the raw matrix and publishes keys through the shared input service. The built-in T-Deck attachment uses its board keymap; other boards can attach the same controller to a named I2C bus. Registers its keyboard backlight for `setterm backlight`, using the keyboard firmware's brightness command. |
| `stc8h-keyboard` | Elecrow STC8H companion-MCU keypad | `i2c=<bus> addr=0x6c\|0x6d`; optional `alt_addr=0x6c\|0x6d backlight=<pwm-pin>` | Reads finished key codes from the STC8H scanner and publishes them through the shared input service. The address identifies the ThinkNode M9 board revision; with `alt_addr` declared, the driver probes both. Arrow, enter, and printable codes follow the CardKB map. Keycaps map Home to app exit, Back to escape, Messages/Maps/Pin to F1/F2/F3, and long-press Pin to F4. The scanner cannot emit tab, pipe, backslash, brackets, or several other characters, so the Message key arms a one-shot compose layer for the next key: space or `t` gives tab, `p` gives `\|`, `b` backslash, `e` `=`, `5` `%`, `6` `^`, `9`/`0` `[`/`]`, `(`/`)` `{`/`}`, `,`/`.` `<`/`>`, `g` a backtick, and `n` `~`. The keypad has no control key, so `a`, `c`, `f`, `o`, `s`, `v`, `x`, `y`, and `z` give Ctrl+A, Ctrl+C, and so on: select all, copy, find, open, save, paste, cut, redo, and undo in the editors. Symbols and shortcuts are one-shot: each takes its own Message press. Composed arrows navigate instead: up and down page through the terminal scrollback, and right is tab, which the keypad cannot send any other way. Composed backspace is delete: a held backspace only repeats. Composed left sends a plain left arrow and disarms the layer. Up, down, right, and backspace keep the layer armed for that same key only, so repeated presses and a held backspace keep working; any other key ends the layer and is sent as itself. A second Message press or a two-second timeout disarms it. The optional backlight binding registers PWM illumination for `setterm backlight`. |
| `t-deck-max-keyboard` | LilyGO T-Deck Max keyboard | `i2c=<bus> addr=0x34 [reset=<pin>] [irq=<pin>] [backlight=<pwm-pin>]` | Fixed 4x10 matrix, navigation chords, symbol layer and optional PWM keyboard backlight. |
| `tab5-keyboard` | M5Stack Tab5 70-key keyboard | `i2c=<bus> addr=0x6d [irq=<pin>]` | Normal-mode press/release events, runtime keymaps, optional active-low interrupt with polling fallback. Accepts an already configured address from `0x08` to `0x77`. |
| `tca8418` | Generic TCA8418 matrix keyboard | `i2c=<bus> addr=0x34 [rows=1..8] [cols=1..10] [reset=<pin>] [irq=<pin>]` | Defaults to an 8x10 reference map; supports user mappings through `input keymap`. |
| `lilygo-pager-keyboard` | LilyGO T-LoRa-Pager keyboard | `i2c=<bus> addr=0x34 [reset=<pin>] [irq=<pin>] [backlight=<pwm-pin>]` | Fixed 4x10 Pager wiring and symbol layer, with optional PWM backlight controlled by `setterm backlight`. |
| `cl32-core` | Integrated Pi0cket CL-32 ATmega808 controller | `i2c=<bus> addr=0x08` | Fixed Pi0cket CL-32-only `core0`; polls keyboard press/release events into `keyboard0`, provides `battery0` from the AVR voltage, USB-power, and charging state, and controls keyboard illumination through `setterm backlight`. The AVR retains its keyboard-activity timeout and fade. It is not runtime-probeable or detachable. |
| `gpio-keys` | Active-low pull-up buttons | One or more `key:<name>=<gpio>` bindings | Publishes press/release keyboard events and releases all GPIO claims on detach. |
| `gpio-matrix` | Direct GPIO keyboard matrix | Contiguous `row0=<gpio>` … `row7=<gpio>` and `col0=<gpio>` … `col9=<gpio>`; optional `drive=0\|1 diodes=0\|1 debounce-ms=1..100` | Scans up to 8×10 keys with Espressif's keyboard component. Uses active-low open-drain drive, input pull-ups, and ghost detection by default. Registers a configurable source keymap; initial mappings report raw physical events. See [GPIO keyboard matrices](expansion.md#gpio-keyboard-matrices). |
| `mcp23017-keyboard` | Polled I2C keyboard matrix | `i2c=<bus> addr=<0x20..0x27>` with contiguous `row0` … `row6` and `col0` … `col6` bindings | Uses GPA0–GPA6 for rows and GPB0–GPB6 for columns. Each binding takes the pin number within its bank. The driver owns the entire expander and polls without an interrupt. `drive=1` drives columns instead of rows. `diodes=1` disables ghost suppression for a diode matrix. `debounce-ms` accepts 1–100 and defaults to 10. Physical IDs start at 1 in row-major order. Load a source keymap to produce typed characters. |
| `ps2-keyboard` | PS/2 scan-code set 2 keyboard | `ps2=<bus>` | Publishes canonical keyboard press/release events from an exclusive PS/2 bus. |
| `ps2-mouse` | Standard three-button PS/2 mouse | `ps2=<bus>` | Enables reporting and publishes relative pointer motion and button events. |
| `trackball` | Four-channel GPIO trackball | `up=<gpio> down=<gpio> left=<gpio> right=<gpio> [pull=0\|1\|2]` | Counts both interrupt edges on each direction input and publishes relative pointer deltas. Pull defaults to `1` (up); `0` is none and `2` is down. Pins must be distinct. The push switch is independent. |
| `analog-joystick` | Two-axis analog joystick | `x=<scalar-stream> y=<scalar-stream> min=<value> center=<value> max=<value>`; optional `deadzone=<value>` | Normalizes two scalar streams into X/Y axis events without generating keys. |
| `rotary-encoder` | Quadrature rotary encoder | `a=<pin> b=<pin> [horizontal=0\|1] [button=<gpio-or-controller:line>]` | Publishes one Up/Down key per detent. `horizontal=1` selects Left/Right. The optional active-low push switch publishes Enter on release. |
| `seesaw-encoder` | Adafruit I2C seesaw rotary encoder | `i2c=<bus> addr=<0x36..0x3d>`; optional `invert=0\|1 keys=0\|1 long_ms=<0..5000> led=0\|1 led_level=<1..255>` | Accepts only seesaw product 4991. Polls the encoder delta and the push switch on seesaw pin 24 every 15 ms. Publishes Up or Down per detent, Enter on a short press, and Escape on a press held for `long_ms` (default 600; 0 disables Escape). Registers an x1 encoder endpoint with clockwise positive; `encoder reset` writes the seesaw position to zero. `keys=0` keeps only the endpoint. The GRB LED on seesaw pin 6 flashes blue on a turn, green on Enter, and red on Escape, scaled by `led_level` (default 32); `led=0` keeps it dark, and detach turns it off. Attach performs a seesaw software reset. |
| `ft6336` | Board-integrated FT6336 touch controller | Board-defined I2C, address, reset, and IRQ bindings | Publishes absolute pointer events as a default board attachment. |
| `gt911` | GT911 capacitive touch controller | `i2c=<bus> addr=0x5d irq=<pin> rotation=<0..3>`; optional `alt_addr=0x14 reset=<pin> power=<pin> active=<0\|1> home_key=<numeric-key> swap_xy=<0\|1>` | Polls absolute pointer events into the shared input service and retains state between fresh frames. Axis swapping precedes rotation and is off by default. Optional reset performs interrupt-pin address selection; optional power controls the touch rail (default active high). Both declared addresses are claimed. The Home pad can emit a key tap on release. |
| `mgc3130` | MGC3130/Skywriter 3D gesture sensor | `i2c=<bus> addr=0x42\|0x43 transfer=<pin> reset=<pin> rotation=<0..3>`; optional `airwheel=0\|1` | Registers in the `gesture` input class and uses the open-drain transfer handshake to publish normalized X/Y/Z axes, recognized gesture/tap/AirWheel events, and buttonless display-scaled absolute hover motion. It is not registered as a touch source, because the five electrode regions do not provide a continuous drawing surface. AirWheel defaults on; set it to 0 to make the mutually exclusive circle gestures available. Use `gesture bind` to map its generic gesture events to local keys, scripts, or other shell commands. |
| `pcf85063` | PCF85063 real-time clock | `i2c=<bus> addr=0x51`; optional `irq=<pin>` | Registers an RTC provider with wall-clock, alarm, timer, and optional interrupt support. |
| `pcf8563` | PCF8563 / BM8563 real-time clock | `i2c=<bus> addr=0x51`; optional `irq=<pin>` | Registers an RTC provider with calendar, minute-resolution alarms, countdown, and optional active-low interrupt support. Calendar dates use 2000–2099 with the century bit cleared. Low-voltage status marks the clock unreliable until the date is set. A new or unpowered RTC may have an invalid calendar; set it with `date YYYY-MM-DD` then `time HH:MM:SS`, or `ntp` after connecting Wi-Fi. Valid saved time is preserved on boot. Nonzero alarm seconds are unsupported; countdown accepts 1–255 seconds or whole minutes up to 255 minutes. |
| `ds3231` | DS3231 real-time clock | `i2c=<bus> addr=0x68`; optional `irq=<pin>` | Registers an RTC provider with a 2000–2099 calendar, second-resolution Alarm 1, and optional active-low INT/SQW interrupt. Oscillator-stop status marks time unreliable until it is set. Reads accept 12-hour or 24-hour format; writes use 24-hour format. Countdown is unsupported; Alarm 2 interrupts are disabled. |
| `shtc3` | SHTC3 temperature and humidity sensor | `i2c=<bus> addr=0x70` | Registers temperature and humidity providers. |
| `battery-adc` | ADC battery monitor | `adc=<pin> divider=<1000..10000>` | Registers a battery provider using the configured divider ratio in thousandths. |
| `bq27220` | BQ27220 fuel gauge | `i2c=<bus> addr=0x55` | Reads battery voltage and gauge-reported state of charge; charging state is inferred from the discharge flag. |
| `lc709203f` | LC709203F single-cell Li-ion fuel gauge | `i2c=<bus> addr=0x0b`; optional `capacity=<mAh> profile=0\|1 temp=<decic> apa=<value>` | CRC-checked voltage and state of charge; follows configured battery capacity. No charger-state measurement. |
| `max17048` | MAX17048 fuel gauge | `i2c=<bus> addr=0x36` | Registers a battery provider with gauge-reported voltage and state of charge. The chip does not report charger or external-power state, so charging remains unknown unless another provider supplies it. |
| `cw2017` | CW2017 fuel gauge | `i2c=<bus> addr=0x63` | Registers a battery provider with cell voltage and state of charge. Preserves the resident cell-specific BATINFO profile. Without a loaded profile or valid SOC, battery percentage uses the service's voltage estimate. Charging and external-power state are not reported by the gauge. |
| `sy6974` | SY6974B battery charger | `i2c=<bus> addr=0x6b`; optional `input_voltage=<3900..5400>` in 100 mV steps, `input_current=<100..3200>` in 100 mA steps, `charge_current=<0..3000>` in 60 mA steps, `charge_voltage=<3856..4624>` in 32 mV steps; paired `adc=<pin> divider=<1000..10000>` and optional `power=<pin>` | Checks part identity before disabling the watchdog or changing settings. Registers a charger provider. ADC bindings also register a battery provider with calibrated voltage and hardware charging/external-power state; measurement power is enabled only while sampling. |
| `bq25896` | BQ25896 battery charger | `i2c=<bus> addr=0x6b`; optional `charge_current=<0..3008>` and `charge_voltage=<3840..4608>` | Registers a charger provider; optional values configure milliamps and millivolts within the device's supported steps. |
| `xl9555` | XL9555 16-line GPIO controller | `i2c=<bus> addr=<0x20..0x27>`; optional `output=<0..65535> direction=<0..65535>` | Registers named digital control lines such as `gpiox0:4`; initial output latches are applied before output directions. |
| `ch32v003` | Waveshare CH32V003 eight-line GPIO controller | `i2c=<bus> addr=0x24`; optional `output=<0..255> direction=<0..255>` | Registers `gpiox0:0` through `gpiox0:7`. A direction bit of 1 enables the output. Both masks default to zero, and output levels are loaded before directions. Uses Waveshare's expander firmware. Detach preserves line state and requires every line to be released. |
| `pca9535` | PCA9535 16-line GPIO controller | `i2c=<bus> addr=<0x20..0x27>`; optional `output=<0..65535> direction=<0..65535>` | Registers lines `gpiox0:0` through `gpiox0:15` for other expansion drivers. Defaults to all inputs with high output latches. A direction bit of 1 selects input; 0 selects output. Latches are loaded before enabling outputs; input polarity is non-inverted. No internal pull resistors. Detach preserves hardware levels and is refused while another device owns a line. |
| `mcp23017` | MCP23017 16-line GPIO controller | `i2c=<bus> addr=<0x20..0x27>`; optional `output=<0..65535> direction=<0..0x7f7f>` | Provides GPA0–GPA7 on lines 0–7 and GPB0–GPB7 on lines 8–15. Defaults to direction `0x7f7f` and output `0`. Bits 7 and 15 in the direction mask must be clear for the two output-only lines. Inputs support pull-ups. See [MCP23017 GPIO expansion](expansion.md#mcp23017-gpio-expansion). |
| `es7243`, `es7243e` | Stereo I2S microphone ADC | `i2c=<bus> addr=<7-bit address> i2s=<port> mclk=<gpio> bck=<gpio> ws=<gpio> din=<gpio>` | Publishes a 16000 Hz stereo PCM capture stream with quantized input gain. Select the fitted chip revision explicitly. See [ES7243 microphone ADCs](es7243.md). |
| `es8311-es7243`, `es8311-es7243e` | Shared-I2S DAC and ADC | Same bindings as the standalone ADC plus `dac_addr=<7-bit address> dout=<gpio>`; optional `pa=<gpio-or-controller:line>` | ESP32-S3 playback and capture on one I2S port, with both I2C addresses reserved. See [Shared ES8311 output](es7243.md#shared-es8311-output). |
| `spd2010` | SPD2010 412x412 QSPI display | `host=<1\|2> sclk=<gpio> d0=<gpio> d1=<gpio> d2=<gpio> d3=<gpio> cs=<gpio>`; optional `bl`, `pwm`, `active`, `power`, `power_active`, `keep_power`, `reset`, `clock`, `rotation`, `bgr`, `invert` | Owns a dedicated SPI controller and registers a text/graphics display target. Power and reset accept GPIO-expander lines. See [SPD2010 QSPI display](spd2010.md). |
| `spd2010-touch` | SPD2010 capacitive touch | `i2c=<bus> addr=0x53`; optional `irq`, `reset`, `power`, `active`, `rotation` | Publishes one absolute pointer on the primary display. IRQ, reset and power accept GPIO-expander lines. See [Touch input](spd2010.md#touch-input). |
| `m5ioe1` | M5IOE1 14-line GPIO controller | `i2c=<bus> addr=<0x4f>`; optional `output=<0..16383> direction=<0..16383>` | Registers named digital control lines such as `gpiox0:4`. MODE bit 1 is output. Initial output latches are applied before output directions. I2C idle sleep is disabled on attach. |
| `m5pm1` | M5PM1 power manager | `i2c=<bus> addr=<0x6e>`; optional `irq`, `output`, `direction`, `capacity` | Registers a 5-line GPIO controller, a VBAT battery provider, a shutdown provider, and the GPIO3 PWM0 frontlight. |
| `rx8130` | RX8130CE real-time clock | `i2c=<bus> addr=<0x32>`; optional `irq` | Registers an RTC provider (2000-2099). Weekday is a one-hot bit; clock integrity follows the VLF flag. |
| `bmi270` | BMI270 six-axis IMU | `i2c=<bus> addr=<0x68\|0x69>`; optional `irq`, `rotation=<0..3>` | Loads the Bosch configuration image, then registers an IMU provider for acceleration and angular velocity. |
| `ip2315` | IP2315 USB charger | `i2c=<bus> addr=<0x75> gate=<gpio-or-controller-line>`; optional `watch_sda`, `watch_scl` | Opens a board I2C gate only for each transaction. If the charger latched LED mode, status is reported as unknown and control is refused until VIN is removed. |
| `ublox-mia-m10q` | u-blox MIA-M10Q GNSS receiver | `uart=<bus>`; optional `power=<gpio-or-controller-line>` | Registers a GNSS provider and controls its optional power line around the UART-backed receiver. |
| `pa1010d` | PA1010D GNSS receiver on I2C (Adafruit Mini GPS) | `i2c=<bus> addr=0x10` | Sends PMTK314 for RMC and GGA only, then requires one checksum-valid sentence within 3 s. A background reader drains 32-byte reads, removes the module's 0x0a padding (an LF counts only after a CR), and feeds the NMEA parser; `gnss fix` uses sentences at most 2.5 s old. `gnss disable` sends PMTK314 with all sentences off and keeps the receiver tracking; `gnss enable` restores RMC and GGA. Detach restores the default sentence set with PMTK314,-1. No power control. RMC/GGA provide no position accuracy or PDOP. |
| `nmea` | NMEA 0183 GNSS receiver | `uart=<bus>`; optional `power=<gpio-or-controller-line> active=0\|1` (both or neither) and `alt_baud=<4800..921600>` | Parses streamed RMC/GGA in a background reader; `gnss fix` uses sentences at most 2.5 s old. Detection listens at the configured rate, then `alt_baud`, restoring the configured rate if neither works. Switched receivers require explicit power polarity. `gnss enable` / `gnss disable` use recognized UBX UART1 or CASIC UART0 configuration, read back the output setting, and observe 2.6 s without received bytes before reporting disabled. Binary control replies remain enabled; unexpected periodic output fails the disable check. Baud, sentence rates, power, and UART ownership remain unchanged. Muted receivers are restored on attachment. RMC/GGA provide no position accuracy or PDOP. Failed power-off retains registration for retry. |
| `sim7670` | SIM7670 LTE modem and GNSS receiver | `uart=<bus>`; optional active-high `power=<gpio-or-controller-line>` and active-low `reset=<gpio-or-controller-line>` | Registers modem profile, power/reset, AT/status, GNSS, and a generic IPv4 PPP service bound to the exclusively claimed UART. Without a reset line, the driver can reset through the power line. PPP-enabled targets reserve the UART for network frames until disconnected. |
| `a7682e` | SIMCom A7682E LTE modem | `uart=<bus>`, `power=<gpio-or-controller-line>`, `pwrkey=<gpio-or-controller-line>` | Uses the same modem and IPv4 PPP service. Both GPIO controls are active high at the board interface; PWRKEY requires an inverting transistor to the module. Starts with its supply off, powers on when requested, and releases PWRKEY between pulses. |
| `st25r3916` | ST25R3916 NFC-A reader | SPI: `spi=<bus> cs=<pin> irq=<pin>`; or I2C: `i2c=<bus> addr=<0x50> irq=<pin>`; optional `power=<gpio-or-controller-line>` | Registers an NFC provider for ISO14443A discovery and card reads. I2C uses the same mode bytes as the SPI framing. |
| `bhi260ap` | Bosch BHI260AP six-axis IMU | `i2c=<bus> addr=<address> irq=<pin>` | Uploads the sensor firmware during attachment and registers acceleration, angular-rate, and orientation measurements. |
| `mpu6050` | MPU6050 six-axis IMU | `i2c=<bus> addr=0x68\|0x69`; optional `irq=<pin>` | Registers SI-unit acceleration and angular velocity at 100 Hz, ±2 g and ±250°/s. Polls data-ready status without IRQ; an IRQ binding checks the active-high latched data-ready input. Reads are on demand; no sampling worker or orientation estimate. |
| `qmi8658` | QMI8658 six-axis IMU | `i2c=<bus> addr=0x6a\|0x6b` | Polls data-ready status and registers SI-unit acceleration and angular-rate measurements. The Waveshare board uses fixed `imu0` at `0x6a`. |
| `lsm6ds3tr-c` | LSM6DS3TR-C six-axis IMU | `i2c=<bus> addr=0x6a\|0x6b`; optional `irq=<pin>` | Registers SI-unit acceleration and angular velocity at 104 Hz, ±2 g and ±250°/s. An IRQ binding enables hardware tap, double-tap, tilt, wake, and free-fall gestures and raises acceleration to 416 Hz. Sticky binds `imu0` at `0x6a` with IRQ GPIO7. |
| `drv2605` | TI DRV2605 haptic controller | `i2c=<bus> addr=0x5a`; optional `power=<gpio-or-controller-line>` | Registers a haptic provider for the controller's ROM effects. |
| `pcnt-encoder` | Hardware quadrature encoder | `a=<gpio> b=<gpio> mode=<1\|2\|4>`; optional `invert=<0\|1> pull=<0\|1\|2> filter_ns=<integer>` | Registers a named encoder with explicit x1/x2/x4 counting. See [Encoder counts](encoder.md). |
| `drv8830` | TI DRV8830 brushed DC motor driver | `i2c=<bus> addr=<0x60..0x68>`; optional `int=<gpio> max_mv=<482..5060>` | Registers a motor endpoint for normalized drive, coast, brake and fault handling. Attaches in coast. See [Motor control](motor.md). |
| `gc9112` | GC9112 brushed DC H-bridge | `in1=<gpio> in2=<gpio>` | Registers a motor endpoint with 20 kHz drive, coast and brake. See [Motor control](motor.md). |
| `pwm-servo` | Hobby servo on a native PWM signal | `signal=<gpio>`; optional `min_us`, `max_us`, `min_deg`, `max_deg`, `hz` | Registers a named servo with its signal disabled. `servo` controls it and `expansion detach` releases its GPIO and PWM channel. See [Servo outputs](servo.md). |
| `pca9685` | NXP PCA9685 16-channel PWM controller | `i2c=<bus> addr=<0x40..0x77 except 0x70>`; optional `oe=<gpio-or-controller-line> osc_hz=<20000000..30000000>` | Registers PWM outputs `<device>:0` through `<device>:15`, initially off. All channels share one frequency; reserved or active outputs prevent detach. See [Servo outputs](servo.md#pca9685-expansion-controller). |
| `sdmmc` | Native SD/MMC card slot | `clk=<pin> cmd=<pin> d0=<pin>`; optional four-bit set `d1=<pin> d2=<pin> d3=<pin>` and `power=<gpio-or-controller-line> active=<0\|1>` | Built-in slots register as fixed `storage0`; runtime attachments mount removable FAT storage at `/sdcard`. Classic ESP32 uses its native slot-1 pins. An optional power rail cycles off for 80 ms, then on for 120 ms before card initialization (default active high). |
| `sdspi` | SPI microSD card adapter | `spi=<bus> cs=<pin>` | On boards without built-in SD, mounts removable FAT storage at `/sdcard`; run `disk umount` before detach. |
| `neopixel` | WS2812/NeoPixel GRB strip | `data=<pin> count=<1..256>` | Claims the data GPIO and registers a named strip for the `neopixel` command and script API. |
| `audio-pwm` | LEDC PWM mono audio output | `pwm=<pin>` | Claims the PWM GPIO and registers a 16 kHz mono playback device. One instance can be attached. |
| `audio-pdm` | PDM microphone input on ESP32-S3 | `i2s=i2s0 clk=<pin> din=<pin>`; optional `power=<gpio-or-controller-line> slot=0\|1` | Registers `<name>.capture` as exclusive 16 kHz, signed 16-bit mono PCM. Power and DMA are enabled on stream open and released on close; slot 0 selects the left microphone channel. Sticky binds `mic0`. |
| `himax-hx6538` | Himax HX6538 SSCMA JPEG camera | `spi=<bus> cs=<cs>`; optional `ready`, `reset`, `power`, `clock` in kHz | Uses factory firmware to sample JPEGs at camera-reported resolutions. Control lines accept GPIO expanders. See [Himax HX6538 camera](himax-hx6538.md). |
| `esp32-camera` | DVP camera | `d0=<pin>` through `d7=<pin>`, `vsync=<pin> href=<pin> pclk=<pin> xclk=<pin>`; either `i2c=<bus>` or `siod=<pin> sioc=<pin>`; optional `pwdn=<pin> reset=<pin>` | On ESP32-S3 with PSRAM, claims GPIOs and the DVP capture peripheral. Captures JPEG and, on supported sensors, RGB565. Named SCCB buses can be shared with other devices. Direct-pin SCCB reserves the configured I2C controller. Registers the device name as an exclusive video source. Capture starts on demand. Active owners or leased frames prevent detach. |
| `pcm1808` | PCM1808 four-wire I2S ADC | `mclk=<pin> bck=<pin> ws=<pin> dout=<pin>` | Requires `expansion_i2s`, claims four GPIOs and a runtime I2S controller, then registers a 16 kHz stereo capture device and stream. One instance can be attached. |
| `inmp441` | INMP441 I2S microphone, optional shared playback | `i2s=<port> bck=<pin> ws=<pin> din=<pin>`; optional `slot=0\|1 dout=<pin> power=<pin>` | Registers mono 16 kHz capture. With `dout`, also registers stereo playback on the same clocks and controller. Optional active-high power is sequenced around both streams. Shares one instance with `ics43432`. |
| `ics43432` | ICS-43432 I2S microphone, optional shared playback | Same bindings as `inmp441` | Uses the shared 32-bit Philips-I2S transport, right or left capture slot, and optional DAC/amp power switching. Included in the `inmp441` package group. |
| `es7210` | ES7210 I2S microphone array | `i2c=<bus> i2s=<port> mclk=<pin> bck=<pin> ws=<pin> din=<pin>` | Requires I2C and `expansion_i2s`, claims its bindings, then registers a 16 kHz stereo capture device and stream with microphone-gain control. One instance can be attached. |
| `pcm5102` | PCM5102A three-wire I2S DAC | `i2s=<port> bck=<pin> din=<pin> rck=<pin>` | Requires `expansion_i2s`, claims the selected runtime I2S controller and three GPIOs, then registers a 16 kHz stereo playback device and stream. One instance can be attached. |
| `i2s-output` | Generic I2S DAC or speaker amplifier | `i2s=<port> bck=<pin> din=<pin> rck=<pin>` | Claims the selected runtime I2S controller and registers the same 16 kHz stereo playback device and stream for an integrated or external Philips-I2S receiver without assuming a specific DAC. |
| `es8311-es7210` | ES8311 playback with ES7210 capture | `i2c=<bus> i2s=<port> mclk=<pin> bck=<pin> ws=<pin> din=<pin> dout=<pin>`; optional `pa=<pin>` or `pa_line=<gpio-or-controller-line>` | ESP32-S3 primary audio backend with stereo capture and playback. Use `pa_line` for an active-high amplifier enable controlled by an I/O expander. |
| `es8311-duplex` | ES8311 duplex codec | Same bindings as `es8311-es7210` | ESP32-S3 primary audio backend with mono codec capture and playback. Freenove registers it as fixed `audio0`. |
| `esp32-dac` | Classic ESP32 internal DAC | `pos=gpio25\|gpio26`; optional `neg=gpio25\|gpio26 amp=<pin> active=0\|1` | Registers a primary playback backend. ODROID-GO and TTGO VGA32 provide fixed `audio0` attachments. |

Manual profiles are useful when another app or workflow operates the hardware
but SolarOS still needs to prevent conflicting claims:

```text
expansion attach manual radio0 spi0 cs=gpio10 irq=gpio4 reset=gpio5
expansion attach manual sensor0 i2c0 addr=0x40
expansion detach radio0
```

For camera SCCB control, use either an existing named I2C bus or both SIOD/SIOC
GPIO bindings. Supplying both modes, only one SCCB pin, or neither mode is
rejected. With `i2c=i2c0`, the bus supplies SDA/SCL wiring and retains its other
devices when the camera stops. The camera keeps a bus lease until detach;
`d0`..`d7`, `vsync`, `href`, `pclk`, and `xclk` remain GPIO bindings.
On Pi0cket CL-32, the expansion connector's camera control signals use the board-owned
`i2c0`, so select `i2c=i2c0` alongside the camera's DVP pin assignments. After
attachment, `camera status` initializes and probes the camera, and
`camera capture <path>` captures a JPEG. The direct-pin mode retains
`siod=<pin> sioc=<pin>` and reserves the SCCB controller selected by the firmware.
OV-series sensors with native JPEG output retain their hardware encoding.
Raw-only sensors such as GC2145 and GC0308 use RGB565 capture and software JPEG
encoding up to VGA. JPEG streams and snapshots use the same commands for both.

`camera resolutions` shows the supported sizes for each format. The OV2640,
OV3660, OV5640, GC0308, and GC2145 also support direct RGB565 file capture up to
VGA. For example, `camera capture /frame.rgb565 qvga --format rgb565` saves
153,600 bytes. The file contains packed pixels in row order, high byte first,
with two bytes per pixel and no header or row padding. Keep the dimensions
for loading the file. RGB565 capture bypasses JPEG encoding and writes the
leased camera buffer directly.

Binding names may be explicit (`spi=spi0`, `i2c=i2c0`) or, where unambiguous,
supplied as positional bus names. `ce=` aliases `cs=` and `rst=` aliases
`reset=` for common module labels.

The name `display0` is reserved for the board's primary display attachment.
Use another name such as `lcd0` for a runtime-attached display. The seven
integrated-display drivers attach before display-service initialization when a
board profile declares them as fixed defaults. When a controller driver is not
already attached, a later attachment registers an auxiliary target for
`display test`, graphical sessions, and applications. Each controller driver
supports one attached instance. A fixed board default cannot be detached.

Select the RFM69 driver from the module variant, not from the requested power.
The `rfm69h` driver uses PA1 through 13 dBm, PA1+PA2 through 17 dBm, and applies
the datasheet high-power OCP/TestPA settings only during 18-20 dBm transmit.
Those settings are restored before standby, receive, or sleep. Both module
families require 3.3 V power and a band-appropriate antenna.

### WS2812/NeoPixel strip

Use a runtime-safe expansion GPIO for DIN. The driver uses an ESP32 RMT transmit
channel and supports up to 256 GRB pixels per attached strip:

```text
5V supply + -> strip 5V       supply GND -> strip GND and SolarOS board GND
GPIO1 -> level shifter -> strip DIN

expansion attach neopixel pixels0 data=gpio1 count=8
neopixel set pixels0 0 32 0 0
neopixel fill pixels0 0 0 16
neopixel clear pixels0
expansion detach pixels0
```

Use an external supply sized for the strip; full-white WS2812 pixels can draw
roughly 60 mA each. Do not power a multi-pixel strip from a board GPIO. A 3.3 V
data signal may work with short wiring when the strip supply is low enough, but
a 3.3-to-5 V logic-level shifter is the reliable arrangement. Put the usual
bulk capacitor across the strip supply and a small series resistor near DIN.

### LEDC PWM audio output

Use a runtime-safe PWM pin. The driver updates an 8-bit, 78.125 kHz LEDC carrier
from a GPTimer-paced 16 kHz mono PCM stream. It registers the attached name as
an audio device and `<name>.playback` as its stream:

```text
expansion attach audio-pwm pwm0 pwm=gpio1
audio device pwm0
audio default pwm0
aplay /audio/example.mp3
```

`audio default` is runtime-only because attached expansion devices are also
runtime-only. Run `audio default auto` to return to the first compatible output.
Detaching the selected device also returns selection to `auto`.

Do not connect a speaker directly to the GPIO. The pin provides a 3.3 V PWM
signal centered near 50 percent duty during silence. Use a reconstruction
low-pass filter, a DC-blocking/coupling stage, and an amplifier suitable for the
speaker impedance. Keep the board and amplifier grounds common. Stop playback
before detaching; detach reports busy while the playback stream is open.

### PCM5102A I2S audio output

Wire the module's BCK, DIN, and RCK pins to three runtime-safe output GPIOs and
connect SCK to ground. The driver is an I2S master in Philips format with
32-bit slots, so its 16-bit stereo stream supplies the 64 BCK cycles per frame
needed by the PCM5102A PLL at 16 kHz. The attached name becomes an audio device
and `<name>.playback` becomes an exclusive 16 kHz, signed 16-bit stereo PCM
sink:

```text
PCM5102A VCC -> module-rated supply   PCM5102A GND -> SolarOS GND
PCM5102A SCK -> GND                   PCM5102A BCK -> GPIO1
PCM5102A DIN -> GPIO2                 PCM5102A RCK -> GPIO3

expansion attach pcm5102 dac0 i2s=i2s1 bck=gpio1 din=gpio2 rck=gpio3
audio device dac0
audio default dac0
aplay /audio/example.mp3
```

The example pins are the Waveshare board's runtime-safe expansion GPIOs. Mono
streams are duplicated to left and right. Volume is applied in software before
samples reach I2S. Select a runtime-safe controller explicitly with the
`i2s=` binding; this leaves other I2S controllers available to onboard audio
or composite video. The
PCM5102A output is line level: use a powered input or a suitable amplifier, not
a passive speaker. Stop playback before detaching; detach reports busy while
the playback stream is open. Run `audio default auto` after testing to restore
automatic output selection.

### LC709203F battery fuel gauge

Connect the Adafruit breakout's VIN to 3.3 V for ESP32 logic, GND to common
ground, and SDA/SDI and SCL to a named I2C bus. Connect the actual single-cell
Li-ion battery to the breakout's battery sockets. Its two battery sockets are
parallel: use one for the cell and the other for the board's battery connection.
The battery powers the gauge chip; VIN supplies the I2C pull-ups and level
shifters. The fixed 7-bit address is `0x0b`.

```text
expansion attach lc709203f battery0 i2c=i2c0 addr=0x0b capacity=3000
battery status
battery capacity 3000
```

The driver wakes the gauge, checks each read's CRC, and registers the battery
service's voltage and gauge-reported percentage. It does not measure charger
status or USB power presence. Successful samples are cached for two seconds;
I2C and CRC failures return errors rather than estimated percentages.

`capacity` is the attachment's fallback in mAh (default 500). A nonzero
`battery capacity` setting takes precedence and updates the gauge's APA setting
on the next sample. APA uses the closest characterized Type-01/Type-03 cell
capacity: 100, 200, 500, 1000, 2000, or 3000 mAh. Other cell/IC variants can
specify `apa=1..255` to use their manufacturer's adjustment value instead.
`profile=1` is the default Adafruit 3.7 V nominal / 4.2 V charge profile;
`profile=0` selects the other profile stored in the chip.

Without a thermistor, `temp=250` supplies an assumed 25.0 °C to the gauge's
algorithm. This is compensation input, not a temperature measurement.
`temp` accepts -200 through 600 in tenths of a degree Celsius. No interrupt
wire is required. Detach removes the provider but leaves the gauge operating
so battery tracking continues. Select the `lc709203f` firmware group on boards
with expansion I2C.

### INMP441 and ICS-43432 I2S microphones

Power the microphone from 3.3 V, connect its SCK/WS/SD to `bck`/`ws`/`din`,
and tie L/R to ground or 3.3 V. It needs no MCLK or I2C connection.
`slot=0` selects the first received stereo slot; `slot=1` selects the second.
The default is 0. The driver reads 24-bit microphone data in 32-bit Philips-I2S
slots and exports its most significant 16 bits as mono PCM at 16 kHz.
Startup samples are discarded before capture opens.
Use driver `ics43432` for ICS-43432 hardware with the same bindings. For that
microphone, tie CONFIG to GND and LR low for slot 0 or high for slot 1.

```text
expansion attach inmp441 mic0 i2s=i2s1 bck=gpio14 ws=gpio15 din=gpio17 slot=1
arecord -d 5 -i mic0.capture /sdcard/microphone.wav
```

Add `dout=gpio16` to send playback data to an I2S DAC or MAX98357 amplifier.
Both receivers can share that data line and the same BCK/WS clocks:

```text
expansion attach inmp441 audio0 i2s=i2s1 bck=gpio14 ws=gpio15 din=gpio17 slot=1 dout=gpio16
audio default audio0
```

This attachment provides `audio0.capture` (mono) and `audio0.playback`
(stereo). Capture and playback can run together at 16 kHz. Mono playback is
duplicated to both outputs; volume is applied in software. The output remains
silent when only capture is open. Use `arecord`, `recorder`, or typed streams
for this expansion input; `audio mic` measures the board audio backend.

Detach an existing `pcm5102`/`i2s-output` attachment before attaching this
combined configuration. The clocks, pins, and I2S controller have one owner.
Close both capture and playback streams before detaching. Select the
`inmp441` firmware group on boards with `expansion_i2s`.

Both drivers accept optional `power=<gpio>` for an active-high DAC/amplifier
power switch. The driver enables power and waits 20 ms before starting I2S.
Power stays on while either stream is open, including capture-only use of
shared clocks. On final close, it stops I2S and drives BCK, WS, and DOUT low
before disabling power. Keep the microphone powered from an always-on supply
when its clocks are shared with the switched outputs.

### PCM1808 I2S audio input

The driver makes the ESP32 the I2S clock master. Configure the PCM1808 mode
pins before power-up: `MD1=LOW`, `MD0=LOW` selects slave mode and `FMT=LOW`
selects 24-bit Philips I2S. Wire the driver MCLK signal to the module's SCKI or
SCK pin. The PCM1808 mode pins are hardware straps, not runtime driver GPIOs:

```text
PCM1808 +5V -> SolarOS 5V               PCM1808 3.3V -> SolarOS 3.3V
PCM1808 GND -> SolarOS GND
PCM1808 MD1 -> GND                      PCM1808 MD0 -> GND
PCM1808 FMT -> GND                      PCM1808 SCKI/SCK -> GPIO1
PCM1808 BCK -> GPIO2                    PCM1808 LRCK -> GPIO3
PCM1808 DOUT -> GPIO17

expansion attach pcm1808 adc0 mclk=gpio1 bck=gpio2 ws=gpio3 dout=gpio17
audio device adc0
arecord -d 5 -i adc0.capture /sdcard/pcm1808.wav
```

The example uses all four runtime-safe Waveshare expansion GPIOs. The driver
generates 4.096 MHz MCLK and 64 BCK cycles per 16 kHz stereo frame. It receives
the converter's 24-bit I2S slots, keeps the most-significant 16 bits, and
publishes `adc0.capture` as an exclusive signed 16-bit stereo PCM source. It
uses the board's runtime I2S controller (I2S1 on current ESP32-S3 profiles), so
it can coexist with fixed onboard audio on I2S0 but not with another attachment
that owns I2S1. Stop recording before detach. A raw PCM1808 circuit requires
the analog supply, digital supply, reference components, and input network from
the manufacturer reference design; follow the breakout's own supply markings
when using a module. Common modules expose separate `+5V` analog and `3.3V`
digital supply pins; both rails must be powered.

### Stream Display Link

`stream-dlp` requires the `stream_dlp` firmware group. It accepts an existing
exclusive duplex byte stream with `stream=<id>`. The optional
`timeout-ms=<ms>` is 100..60000, default 5000; it sets discovery and the minimum
command timeout. The stream provider handles UART, TCP, or radio setup.
The supplied device name becomes the display target name. Four named DLP
endpoints can be attached across the SPI and stream drivers.

Both drivers accept optional `compressed=0|1`, default 0. Set it to 1 to
enable negotiated lossless LZ4 blocks with raw/RLE fallback. Unsupported
servers retain raw/RLE operation. Saving the attachment preserves this
parameter, and reconnects renegotiate server support. Pixel values and
display backend selection are unchanged.

The attachment claims the stream until detach. Release display claims before
detaching; a claimed stream cannot be removed. On a failed presentation, the
next presentation reopens the stream and starts a fresh DLP session with a full
repaint. Changed geometry or format capabilities require a new attachment.
No UART baud negotiation, READY, or reset binding is provided here.

### SPI Display Link

`spi-dlp` requires the `spi_dlp` firmware group, a graphics-capable
runtime, and expansion SPI/GPIO resources. The SPI bus must include MISO and
support transfers of at least 256 bytes. The supplied device name becomes the
display target name. A maximum of four named DLP endpoints can be attached across both drivers.

| Binding | Requirement | Meaning |
| --- | --- | --- |
| `spi=<bus>` | Required | Named host SPI bus |
| `cs=<pin>` | Required | Allowed native GPIO chip select, active low |
| `ready=<pin>` | Optional | Active-high peripheral transport-ready input |
| `reset=<pin>` | Optional | Peripheral-controller reset output |
| `clock=<kHz>` | Optional | Host clock ceiling, 100..40000; default 10000 |
| `reset-ms=<ms>` | Optional | Reset assertion time, 1..1000; default 10 |
| `boot-ms=<ms>` | Optional | Discovery deadline, 100..60000; default 5000 |
| `reset-active=0\|1` | Optional | Asserted reset level; default 0 |
| `compressed=0\|1` | Optional | Enable negotiated lossless LZ4; default 0 retains raw/RLE |

READY and RESET may be wired independently. A READY binding requires the
peripheral's READY capability. Without it, the host polls with the advertised
minimum CS-high interval. Optional reset supports recovery without depending
on a working SPI response. Keep the shared SPI bus available while the
peripheral boots or refreshes.

Wire formats are MONO1, GRAY2, GRAY4, GRAY8, and RGB565 with the high byte first.
Each endpoint advertises the subset it accepts and its preferred format.
The native resolution stays fixed for an attachment. A bridge that continuously
scans a raw LCD maintains that scanout independently of host image uploads.

The DLP SPI profile retains the SDLP v1 fixed 256-byte cells. Optional RLE and
retained-state queries are negotiated after configuration. The host sends
changed rectangles when its native-format image caches are available, and
falls back to full replacements after content loss or when deltas cost more.
Each cache is limited to 256 KiB; allocation failure uses full-frame streaming.
This driver exposes SPI; the portable protocol library also supports ordered
byte streams.

## Wiring Examples

### PCD8544 on ESP32-S3-DevKitC-1

```text
VCC -> 3V3        GND -> GND
CLK/SCLK -> GPIO12
DIN/MOSI -> GPIO11
CE/CS -> GPIO10   DC -> GPIO4   RST -> GPIO5

expansion attach pcd8544 lcd0 spi=spi0 cs=gpio10 dc=gpio4 reset=gpio5
display test lcd0
```

Wire a module backlight according to the module board and use suitable current
limiting when connecting it to 3V3.

### 122x250 monochrome e-paper (SSD1680)

Use `ssd1680` for a four-wire SPI panel with active-high BUSY. The default
`panel=0` profile is **122 × 250 pixels**, with rotation 0 and a 4 MHz SPI clock.
It uses the 2.13-inch V4-style monochrome panel's OTP full and partial waveforms.
Other glass sizes, tri-color panels, and panels requiring a custom RAM LUT need
their own panel profile.

For example, on an ESP32-S3 DevKitC SPI bus:

```text
expansion attach ssd1680 epd0 spi=spi0 cs=gpio10 dc=gpio17 reset=gpio16 busy=gpio15
display mode epd0 refresh=auto
```

Add `rotation=1` or `rotation=3` for 250 × 122 landscape. An optional `power`
GPIO controls an active-high panel supply. `clock` accepts 100 through 4000 kHz.
The `full` firmware flavor includes the driver; custom builds can select the
`ssd1680` group. The same bindings can define a fixed primary `display0` in a
board manifest or an auxiliary display attached at runtime.

`refresh=auto` starts with a full refresh, uses the native partial waveform for
changed images, and performs a full cleanup after five partial updates.
`refresh=partial` and its `refresh=fast` alias use the same cleanup policy;
`refresh=full` uses full refreshes. Unchanged visible images are skipped.
MONO1 raster frames, `display relax`, and display sleep/resume use the common
display services. The controller's byte padding stays outside the visible
122 × 250 geometry.

### GDEY029T71H e-paper (SSD1685)

Use the `ssd1685` driver with `panel=1` for this 2.9-inch black-and-white
panel. Supply 3.3 V and connect BUSY as an active-high input. The optional
`power` GPIO controls an active-high module supply enable. SPI defaults to
10 MHz; `clock` accepts 100 through 10000 kHz.

On a named SPI bus with the following free control pins:

```text
expansion attach ssd1685 epd0 spi=spi0 cs=gpio10 dc=gpio17 reset=gpio16 busy=gpio15 panel=1 rotation=3
display test epd0
display mode epd0 refresh=full
display mode epd0 refresh=auto
expansion detach epd0
```

The native framebuffer is 168x384. Rotations 1 and 3 expose a 384x168 target.
Primary and runtime SSD1685 displays accept MONO1 raster frames, including
rotation, palette inversion, and background borders. The shared frame presenter
converts indexed app frames to monochrome, including Game Boy's four-shade
video. Pulse mode submits raster frames to the same asynchronous scan worker
used for graphics drawing.

All supported EPD drivers provide `display relax [<target> [seconds]]`, including
SSD1683, SSD1685, SSD1677, UC8179, UC8279, and the X4 display wrapper. Recovery
uses native full black/white refreshes, then restores the saved image and
refresh settings. For example, `display relax display0 60` runs for about a
minute; cancel between refreshes with Escape or Ctrl+C.

In `refresh=auto`, the factory waveform starts with a full refresh, skips
unchanged frames, and performs 64 partial updates before the next full cleanup
by default.
`cleanup-every=1..128` changes this OTP cleanup interval. `refresh=partial`
(also accepted as `refresh=fast`) requests
partial updates while a valid previous frame is available; initialization,
sleep/resume, and transfer recovery always begin with a full refresh.
`refresh=full` uses the panel's temperature-dependent full waveform.

The default `refresh=pulse` uses an experimental SSD1685 Fastwave adapter
with the shared per-pixel budgeting and scan worker used by the Elecrow boards.
It retains factory source/gate voltages and sets VCOM to -0.2 V. Contrast,
polarity, ghosting, and timing need validation on the installed panel.
Repeated custom pulses can leave persistent staining.

CL-32 EPD starts with these settings; inspect them with the last command:

```text
display mode display0 cleanup-every=64
display mode display0 cleanup-policy=adaptive
display mode display0 drive-cycles=3
display mode display0 pulse-period=auto
display mode display0 refresh=pulse
display mode display0
```

`drive-cycles=1..32` sets successful activations per changed pixel (default 3).
`pulse-frames=1..32` sets the duration of each drive phase (default 10), and
`waveform-fr=1..12` selects a frame-rate code (default 5, nominal 125 Hz).
Identical frames do not refill budgets. `pulse-scan=async` is the default;
settling pulses continue in the background, and newer targets can replace older
ones between drives. `pulse-scan=sync` finishes the pending drives before
returning. `pulse-period=auto` schedules updates after actual completion.
An explicit `pulse-period=67..1000` limits the new-image interval in milliseconds, independently of settling pulses.

In pulse mode, `cleanup-policy=fixed` schedules a full OTP cleanup every
`cleanup-every` changed images. The default `cleanup-policy=adaptive` cleans
up when a pixel reaches `cleanup-every * drive-cycles` successful drives or
after `4 * cleanup-every` changed images. The default cleanup baseline is 64.
Mode output reports cleanup age, peak drive
exposure, pending pixels, and separate image and scan counters.

`pulse-power=hold|cycle` selects retained supplies or cycling between drives
(default `hold`). `pulse-ramp=normal|fast` changes booster startup duration
(default `normal`). `pulse-spi-khz=100..10000` overrides the clock in pulse
mode, initially using the attachment's SPI clock. `invert=true` swaps drive
polarity for panel testing (default `false`). Use one setting per command.

To return to the factory setup:

```text
display mode display0 refresh=auto
```

The aliases `waveform=fastwave` and `waveform=otp` select `refresh=pulse` and
`refresh=auto`, respectively. Initialization, resume, and mode recovery establish
a full-refresh baseline. An asynchronous failure returns to `refresh=auto`
and attempts a full refresh of the latest accepted image. Pulse mode requires
PSRAM for pixel budgets and worker snapshots, allocated during attachment.
If they cannot be allocated, attachment fails. A later failed mode change
leaves the previous refresh mode selected.

CL-32's e-paper variant uses this panel with SCK GPIO9, MOSI GPIO10, CS GPIO6,
DC GPIO13, reset GPIO12, and BUSY GPIO14. Build `cl_32` for either display.
Its board-owned `cl32-display` adapter detects SSD1685 or ST7305 at startup
and attaches the matching primary driver on these shared SPI/control pins.

### Waveshare 4.2-inch V2 e-paper on ESP32-S3-DevKitC-1

This driver is for the monochrome 400x300 V2 module with the UC8176-compatible
controller path, including driver-board revision 2.2. It is not the
red/black/white `(B)` module.

```text
VCC -> 3V3        GND -> GND
CLK -> GPIO12     DIN -> GPIO11
CS -> GPIO10      DC -> GPIO17
RST -> GPIO16     BUSY -> GPIO15

expansion attach ssd1683 epd0 spi=spi0 cs=gpio10 dc=gpio17 reset=gpio16 busy=gpio15
display test epd0
display mode epd0
display mode epd0 refresh=full
display mode epd0 refresh=fast
expansion detach epd0
```

BUSY is active high. `refresh=auto` is the default: it uses a full waveform for
the first changed frame, then refreshes only the framebuffer rectangle that
changed. After 19 partial updates it reinitializes the controller and performs
a full cleanup refresh. After each partial waveform, the driver synchronizes
the controller's current and previous RAM planes before accepting the next
frame. Unchanged frames are skipped. `refresh=fast` remains a
fast full-frame update. Detach sends the controller to deep sleep before it
releases the SPI and GPIO resources. E-paper is bistable, so the last image
remains visible.
Keep VCC and ESP32 logic at 3.3 V even though recent Waveshare driver boards can
also operate in a 5 V logic domain.
If `expansion detach epd0` reports that the device is busy, run `sessions` and
close the display session that owns `epd0` with `session close <id>` first.

### M5Stack Unit CardKB on ESP32-S3-DevKitC-1

CardKB uses a fixed I2C address of `0x5f`. Connect SDA and SCL to the pins of
the named I2C bus; the DevKit `i2c0` board definition supplies the exact pin
numbers shown by `expansion buses`.

```text
VCC -> 5V         GND -> GND
SDA -> I2C0 SDA   SCL -> I2C0 SCL

expansion attach cardkb cardkb0 i2c=i2c0 addr=0x5f
expansion devices
expansion detach cardkb0
```

Each I2C read returns one key value, or zero when no key is pending. Printable
characters, Enter, Escape, Tab, Backspace, Delete, and the four arrows feed the
shared SolarOS input path. CardKB reports one value after release, so host-side
key repeat is not available. Its values 128 through 175 are private Fn
combinations and are ignored instead of being confused with SolarOS logical
keys.

### M5Stack Tab5 Keyboard

The [Tab5 Keyboard (A164)](https://docs.m5stack.com/en/tab5/Tab5_Keyboard)
is a 3.3 V, 70-key I2C keyboard with a default address of `0x6d`. Connect
3.3 V, GND, SDA, and SCL to the corresponding board supply and named bus.
INT is optional; connect it to a free, input-capable GPIO and pass `irq=<pin>`.
Use `expansion status` and `expansion layout` to find the board's buses and pins.

The `waveshare_esp32_s3_sim7670g_4g_epaper` profile attaches this keyboard
automatically as fixed `keyboard0` on `i2c0` at `0x6d`, with INT on GPIO14.
The board reserves GPIO39 for KEY, GPIO40 for Down, and GPIO41 for Up.
Use `input test keyboard0` to inspect its event count and last event. Fixed
board attachments cannot be detached or attached a second time from the shell.

On boards without a fixed Tab5 attachment, attach a connected keyboard with:

```text
expansion attach tab5-keyboard keyboard0 i2c=i2c0 addr=0x6d
input sources
input keymap keyboard0 show
expansion detach keyboard0
```

For interrupt operation, append an available GPIO binding, for example
`irq=gpio1` when GPIO1 is free on the board. Falling INT wakes the keyboard
worker. It also polls every 50 ms to cover missed edges; without INT it polls
every 10 ms. These are worker intervals, not guaranteed input latency.

The driver selects Normal mode and maps both press and release events into
the common input service, including host key repeat. Aa acts as held Shift,
Ctrl and Alt are held modifiers, and Sym selects the printed symbol layer
while held. Hold Sym and press Left for Home, Right for End, Up for Page Up,
or Down for Page Down. Character-mode latch and double-click behavior is not used.
Letters and navigation keys carry HID usages. Printed punctuation uses logical
character mappings without HID usages; raw HID forwarding requires a mapping
that supplies the appropriate usages and modifiers.

Physical IDs are `1 + row * 14 + column`, with rows `0..4` and columns `0..13`.
Use `input keymap keyboard0 load <path>` and `input keymap keyboard0 reset`
to customize or restore the built-in map. This driver uses runtime keymaps;
it is not a `SOLAR_OS_KEYMAP_PROFILE` desktop/build profile.

The firmware has a 32-event FIFO and no overflow status flag. The driver retries
temporary errors when reading the keyboard mode or queue count. If clearing INT
fails, fallback polling continues to read the queue. A detected full queue,
malformed event, input queue failure, or unreliable FIFO read releases tracked
keys and triggers reconfiguration with a cleared FIFO. Release and press keys
again after recovery.

Detach stops the worker and removes its GPIO handler, releases keys, and
restores the previous keyboard mode and interrupt configuration. It leaves
the named I2C bus available to other devices. If restoring configuration fails,
ownership is retained so detach can be retried. Attaching clears old queued
events; RGB settings and the persistent I2C address are not changed.

Custom flavors can enable `tab5_keyboard = true` in `[groups]` or select
`expansion_tab5_keyboard` in `[packages]`. The full flavor includes it on
ESP32 and ESP32-S3 boards with expansion I2C support. `addr` selects the current
device address; it does not reprogram the keyboard.

### TCA8418 matrix keyboards and mappings

`tca8418`, `inputronic-keyboard`, `lilygo-pager-keyboard`, and
`t-deck-max-keyboard` share the same controller backend, FIFO recovery, and matrix-to-input mapper. Each
attachment owns one controller and input source. The fixed controller address
is `0x34`; multiple controllers require separate named I2C buses.
RESET and INT bindings are optional. RESET is active low and is pulsed before
the first probe. FIFO polling works with or without INT.

The generic `tca8418` driver accepts `rows=1..8` and `cols=1..10`, defaulting
to 8 rows and 10 columns. The branded drivers select their own fixed geometry
and mapping. Generic TCA8418 has no PWM dependency; the Pager and T-Deck Max profiles support optional keyboard backlight.

```text
expansion attach tca8418 keyboard1 i2c=i2c0 addr=0x34 rows=4 cols=10
input keymap keyboard1
input keymap keyboard1 load /sd/keymap.json
input keymap keyboard1 reset
```

The generic default is a reference wiring map. These are the keys under the
US keyboard layout; HID usages pass through the active SolarOS keyboard
layout for translation.

| Row | Columns 0 through 9 |
| --- | --- |
| 0 | Q W E R T Y U I O P |
| 1 | A S D F G H J K L Enter |
| 2 | Left Shift Z X C V B N M Backspace Left Control |
| 3 | Space Tab Escape Caps Lock Left Alt Left Down Up Right Delete |
| 4 | 1 2 3 4 5 6 7 8 9 0 |
| 5 | F1 F2 F3 F4 F5 F6 F7 F8 F9 F10 |
| 6 | Minus Equals Left bracket Right bracket Backslash Semicolon Quote Grave Comma Period |
| 7 | Left GUI Right Control Right Shift Right Alt Right GUI F11 F12 Insert Home End |

Rows and columns are zero-based in mapping files. The physical event ID is
`1 + row * 10 + col`, even when fewer than ten columns are enabled.
The controller's matrix geometry is selected at attachment; mapping files
cannot change it.

The input service manages each source's mapping, modifier state, symbol and
fn layers, and tap/hold selectors. `input keymap` lists mapping support;
`input keymap keyboard1 show` inspects the active map. See
[source keymaps](input.keymap.md) for physical-key selectors, compatible
matrix selectors, JSON fields, and Python/Lua capability queries. The existing
row/column mapping files remain valid for these profiles.

The Pager's built-in profile uses Space as a tap/hold symbol selector and its
Caps-labelled key as a momentary Shift modifier. Unlabelled cells produce no
logical input. The Pager board manifest initializes `lilygo-pager-keyboard`;
scripts that previously selected `tca8418` for the Pager should use this name
to retain its wiring, symbol layer, and backlight binding. The generic
`tca8418` name now selects the reference map. Custom flavors can select the
`lilygo_pager_keyboard` hardware group for the Pager profile.

An opt-in navigation override is provided at
`keymaps/overrides/lilygo-pager-custom.json`. It moves the symbol selector to
the yellow key and adds a Space-held fn layer with HJKL arrows, Home/End, Tab,
Left Alt, parentheses, pipe, Delete, and Escape. Load it at runtime with
`input keymap SOURCE load <path>` or select it as a compiled custom default;
it does not alter the standard profile used by other firmware builds.

### Soldered Inputronic KEYBOARD

The standalone Inputronic KEYBOARD (SKU 333360) uses a TCA8418 at the fixed
I2C address `0x34`. Connect its easyC/Qwiic connector to a 3.3 V supply,
ground, and the SDA/SCL pins of a named I2C bus. Use `expansion bus` to
identify the bus and its pins. A board-owned bus can be shared with other
devices at different addresses. Enable the `inputronic_keyboard` hardware
group in custom flavors; it is included in `full`.

```text
expansion attach inputronic-keyboard keyboard1 i2c=i2c0 addr=0x34
input keyboard
expansion detach keyboard1
```

If RESET is wired to a host GPIO, add `reset=<gpio>` to pulse the active-low
reset and hold it high before probing the keyboard. Otherwise RESET must
have a pull-up to the keyboard supply. If INT is wired, `irq=<gpio>` reserves
that input with a pull-up; FIFO polling still runs without a host interrupt.

Letters use the active SolarOS keyboard layout. Caps Lock starts off and
toggles on each Caps press; Shift reverses letter case. Number and punctuation
keys retain the Inputronic symbol map: Shift+0 through Shift+9 produce
`= ! " # $ % & / ( )`, and Shift+semicolon, Shift+comma, and Shift+period
produce colon, semicolon, and colon. Control/Alt chords and modified arrows
use the common keyboard translation. Enter, Escape, Tab, Backspace, Delete,
arrows, Space, and F1 through F10 feed shells and foreground apps. Held keys
use the shared input repeat settings.

The six FN keys publish physical press/release events with logical key and
HID usage zero for applications to interpret. Their physical IDs are
FN1=78, FN2=79, FN3=17, FN4=18, FN5=19, and FN6=20. They do not emit text.
FIFO overflow or I2C failure clears held keys and modifiers; after recovery,
release and press any still-held key again. Detaching closes the keyboard
source and releases the expansion's bus/address claims. Multiple keyboards
can use separate named buses, each at `0x34`.

### RFM95W on ESP32-S3-DevKitC-1

The RFM95W is a 3.3 V device. Connect an antenna suitable for the module band
before transmitting.

```text
VCC -> 3V3        GND -> GND
SCK -> GPIO12     MISO -> GPIO13
MOSI -> GPIO11    NSS/CS -> GPIO4
RESET -> GPIO5

expansion attach rfm95 radio0 spi=spi0 cs=gpio4 reset=gpio5
radio status radio0
```

The module and driver support FSK, GFSK, MSK, GMSK, OOK, and LoRa. The default
LoRa profile is 868 MHz, 125 kHz bandwidth, SF7, coding rate 4/5,
CRC enabled, explicit headers, sync word `0x12`, and 13 dBm transmit power.
The matching built-in profile applies those settings as one operation:

```text
radio profile apply radio0 lora-eu868
radio send radio0 "hello from SolarOS"
radio recv radio0 5000
```

The built-in `meshcore-eu868` profile is specifically for MeshCore companion
operation in the EU868 region: 869.618 MHz, 62.5 kHz, SF8, coding rate 4/8,
a 32-symbol preamble, private sync word `0x12`, CRC, variable length, and
14 dBm. MeshCore always requires an explicit profile:

```text
job start meshcore radio0 meshcore-eu868
```

`gfsk-eu868` and `ook-eu868` are also built in. Change both ends of a link to
the same profile before exchanging packets. A custom set of settings can be
captured in one of eight persistent NVS user profiles:

```text
radio profile apply radio0 gfsk-eu868
radio config radio0 bitrate 9600
radio profile save radio0 gfsk-9600
radio profile show gfsk-9600
```

Applying a profile leaves the radio in standby and rolls back the complete
configuration and prior state if the driver rejects it. User profiles preserve
every common radio setting, including addressing. Built-in profiles are read-only.
Selecting MSK or GMSK sets the deviation to one quarter of the bitrate, giving
the required modulation index of 0.5. GFSK and GMSK enable Gaussian shaping
with BT=1.0.

FSK-family and OOK packet payloads are limited to 64 bytes by the modem FIFO;
LoRa payloads may contain up to 255 bytes. Fixed length zero selects the
FSK/OOK unlimited FIFO-stream mode used by services such as POCSAG.

The driver polls the radio status registers, so DIO0/IRQ wiring is optional.

### SSD1306 or SH1106 on SolarTerm

Both drivers accept `panel` and `rotation`. Panel numbers are specific to the
controller; select the profile that matches the module:

| Panel | SSD1306 | SH1106 |
| --- | --- | --- |
| `0` (default) | Generic 128x64 | Generic 128x64 |
| `1` | Univision 128x32 | Visionox 128x32 |
| `2` | EastRising 64x48 | 64x32 |
| `3` | Generic 64x32 | Wise 72x40 |
| `4` | EastRising 96x16 | |
| `5` | 96x40 | |
| `6` | EastRising 72x40 | |
| `7` | Winstar 48x64 | |

Rotations `0`, `1`, `2`, and `3` select 0, 90, 180, and 270 degrees.
Rotations 1 and 3 swap the target's width and height. For example, a 128x32
SSD1306 module can expose a 32x128 target:

```text
expansion attach ssd1306 oled0 i2c=i2c0 addr=0x3c panel=1 rotation=1
```

OLED attachments use the named I2C bus for the address probe, initialization,
display updates, and shutdown. This also supports runtime-created buses on
headless boards. Other devices at different addresses can share the bus.
Use the wiring of the selected bus; the SolarTerm example below uses its
default `i2c0` pins.

```text
VCC -> 3V3        GND -> GND
SDA -> GPIO13     SCL -> GPIO14

i2c scan i2c0
expansion attach ssd1306 oled0 i2c=i2c0 addr=0x3c
display test oled0
```

Common modules answer at `0x3c` or `0x3d`. If the image is shifted two pixels
left with two uninitialized columns on the right, reattach it as SH1106:

```text
expansion detach oled0
expansion attach sh1106 oled0 i2c=i2c0 addr=0x3c
display test oled0
```

After an auxiliary display is attached, it can also host a shell session:

```text
session create shell oled0
```

## Classic CAN

Classic CAN controllers attach through `twai-can`; see [Classic CAN](hardware.can.md)
for transceiver wiring, bitrate, frame, and recovery controls.

## Quick reference

Inspect runtime-safe pins and buses before attaching hardware. Use the `io`
application or the `gpio`, `adc`, `pwm`, `i2c`, `spi`, `uart`, `bus`, and
`expansion` commands as documented here. Resource ownership prevents two
drivers, jobs, or sessions from claiming the same hardware concurrently.
