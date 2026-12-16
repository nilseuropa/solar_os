+++
id = "commands.hardware"
title = "Hardware and time commands"
section = "shell"
summary = "Command syntax and examples for hardware, sensors, radios, displays, and time"
aliases = []
keywords = "shell commands hardware display sensors expansion radio gpio time"
packages_any = []
+++
# Hardware and Time Commands

Run `commands` to list the commands available on your device. See the [shell
command reference](commands.md) for shell conventions and other commands.

| Command | Usage | Description |
| --- | --- | --- |
| `usb` | `usb [status\|devices\|mode <off\|device\|host>\|serial ...]` | [USB modes](usb.host.md) and GPIO reuse. |
| `battery` | `battery` | Show voltage, state of charge, power source, charging state, and estimated time left. |
| `battery` | `battery status` | Show the full report, including config, monitor history, short/long window statistics, and estimated full-charge runtime. |
| `battery` | `battery config` | Show battery capacity, voltage thresholds, and configured full-charge runtime. |
| `battery` | `battery capacity [mAh]` | Show or set capacity estimate. |
| `battery` | `battery runtime [hours]` | Show or set expected runtime from full charge to the minimum voltage. Decimal hours are accepted and rounded to minutes; `0` clears the starting estimate. Saved across reboots. |
| `battery` | `battery min_voltage [V\|mV]` | Show or set low-voltage threshold. |
| `battery` | `battery max_voltage [V\|mV]` | Show or set the full-charge voltage used for estimated charge, current, and configured-runtime estimates. |
| `audio` | `audio status` | Show audio state, global speaker level, boost setting, tone queue, and active synth telemetry. |
| `audio` | `audio devices` | List registered audio devices and their capture/playback streams. |
| `audio` | `audio device <id>` | Show one audio device and its native PCM format. |
| `audio` | `audio default [auto\|<id>]` | Show or select the preferred playback device. `auto` restores first-compatible-device selection. |
| `audio` | `audio tone [hz] [ms] [volume]` | Play a diagnostic tone. |
| `audio` | `audio tone-async [hz] [ms] [volume]` | Queue a tone and return its request ID immediately. |
| `audio` | `audio queue` | Show asynchronous tone queue state and counters. |
| `audio` | `audio cancel <request-id>` | Cancel a queued or playing asynchronous tone request. |
| `audio` | `audio level [volume]` | Show or set global speaker level. |
| `audio` | `audio boost [enable\|disable]` | Show or toggle 2× gain on 16-bit PCM playback before it reaches the output driver. Samples that exceed the 16-bit range clip at its limits. Boost starts disabled at boot. |
| `audio` | `audio mute` | Set global speaker level to zero while playback continues. Restore sound with `audio level <1-100>`. |
| `audio` | `audio mic [ms]` | Sample microphone level. |
| `audio` | `audio loopback [ms] [volume]` | Run microphone-to-speaker loopback. |
| `audio` | `audio off` | Stop audio output. |
| `say` | `say [-v <0..100>] [--volume <0..100>] [--pitch <50..200>] [--speed <20..500>] [--drop-if-busy] (--file <path> \| [--] <text...>)` | Queue text for offline speech, or stream a plain UTF-8 text file aloud with live progress. Pitch and speed default to 100. File mode submits bounded chunks through one continuous PicoTTS/audio session, completes paths with Tab, and remains responsive; press Esc or Ctrl+C to stop. Start `speechd` with a PicoTTS voice directory first. |
| `led` | `led [status\|on\|off\|toggle]` | Inspect or control the built-in status LED when available. |
| `camera` | `camera [status]` | Initialize on first use; show sensor, settings, owner, leases, captures, and last error. |
| `camera` | `camera resolutions` | Probe the camera and list supported dimensions with their capture formats. |
| `camera` | `camera capture <path> [<width>x<height>\|qvga\|vga] [--format jpeg\|rgb565]` | Replace the file with a JPEG (default) or uncompressed RGB565. The size aliases mean 320x240 and 640x480. Unsupported format and size combinations fail. |
| `camera` | `camera orientation [normal\|mirror\|flip\|180]` | Show or set normal, horizontal mirror, vertical flip, or both. Applies to future frames until reboot or detach; never saved. Support depends on the driver; 90°/270° is unavailable. |
| `camera` | `camera off` | Stop an idle camera and free its image buffers. The native ESP32 driver also stops the sensor clock. |
| `expansion` | `expansion` | Open the expansion device manager. Browse attached devices and driver categories, inspect details, attach supported drivers, save runtime attachments to the selected startup script, and detach runtime devices. Bus lifecycle remains in the `io` app. |
| `expansion` | `expansion status` | Show expansion capabilities, named buses and leases, connector resources, active devices, and resource claims. |
| `expansion` | `expansion layout [connector]` | Draw the board's physical connector map with live free, releasable, claimed, fixed, power, ground, and NC markers. |
| `expansion` | `expansion scan` | List expansion resources and probe-capable drivers. |
| `expansion` | `expansion drivers` | List registered expansion drivers. |
| `expansion` | `expansion devices` | List fixed board and runtime-attached expansion devices with origin, readiness, startup mode, policy, and bindings. |
| `expansion` | `expansion bus create i2c <name> port=<i2c0\|i2c1> sda=<gpio> scl=<gpio> [speed=<hz>]` | Define a runtime I2C bus on an unused controller and approved expansion pins. |
| `expansion` | `expansion bus create onewire <name> pin=<gpio>` | Define a runtime named 1-Wire bus on an approved expansion pin. |
| `expansion` | `expansion bus create ps2 <name> clock=<gpio> data=<gpio>` | Define an exclusive PS/2 bus on two approved expansion pins. |
| `expansion` | `expansion bus create midi <name> tx=<gpio> rx=<gpio> [baud=<rate>]` | Define an exclusive MIDI bus; SolarOS selects the UART backend and defaults to 31250 baud. |
| `expansion` | `expansion bus create spi <name> host=<spi2\|spi3> sclk=<gpio> mosi=<gpio> [miso=<gpio\|none>] cs=<gpio> [cs=<gpio> ...] [max=<bytes>]` | Define a runtime-routed SPI bus on a board-approved host and expansion pins. |
| `expansion` | `expansion bus create uart <name> port=<uart1\|uart2> tx=<gpio> rx=<gpio> [baud=<rate>]` | Define a lazy runtime UART on an unused controller and approved expansion pins. |
| `expansion` | `expansion bus attach <name>` | Attach a named detachable bus and reserve its endpoint and signal pins. |
| `expansion` | `expansion bus detach <name>` | Detach an idle named bus, preserving its descriptor while releasing its endpoint and signal pins. |
| `expansion` | `expansion bus remove <name>` | Remove an idle runtime bus and release its signal pins. |
| `expansion` | `expansion attach <driver> <name> <resource...>` | Attach a registered expansion driver or manual resource profile. |
| `expansion` | `expansion detach <name>` | Detach an active expansion device and release its resource claims. |
| `expansion` | `expansion attach <board-device-name>` | Restore a detached board device with its manifest bindings and board origin. |
| `expansion` | `expansion export <path>` | Atomically export runtime buses and catalog-backed device attachments as a portable expansion manifest for custom-board generation. |
| `neopixel` | `neopixel [status\|list] [name]` | List attached WS2812/NeoPixel strips. |
| `neopixel` | `neopixel set <name> <index> <red> <green> <blue>` | Set one zero-based pixel and immediately refresh the strip. |
| `neopixel` | `neopixel fill <name> <red> <green> <blue>` | Fill and immediately refresh the strip. Color components are `0..255`. |
| `neopixel` | `neopixel clear\|show <name>` | Clear a strip immediately, or transmit its buffered colors. |
| `midi` | `midi status` | Show MIDI worker, traffic, parser, and queue status. |
| `midi` | `midi monitor` | Print incoming CC and key messages until the app-exit key, `Esc`, or `q` is pressed. |
| `midi` | `midi note-on\|note-off <channel> <note> [velocity]` | Queue a MIDI note message for transmission. |
| `midi` | `midi cc <channel> <controller> <value>` | Queue a MIDI control-change message. |
| `midi` | `midi program <channel> <program>` | Queue a MIDI program-change message. |
| `midi` | `midi send <status> [data1] [data2]` | Queue one validated raw MIDI message. |
| `midi` | `midi stream list` | List configured incoming MIDI CC scalar streams and their latest values. |
| `midi` | `midi stream add\|remove <channel> <controller>` | Register or remove `midi.cc.<channel>.<controller>` as a scalar stream. |
| `midi` | `midi stream clear` | Remove all configured MIDI CC scalar streams. |
| `control` | `control list\|parameters\|bindings` | Inspect normalized controls, native app parameters, or target bindings. |
| `control` | `control create <name> <stream> <min> <max> [smooth=ms] [deadband=value] [invert]` | Normalize a scalar stream as a named continuous control; use `manual` for script-supplied values. |
| `control` | `control bind <name> parameter <path> [pickup=on\|off]` | Bind a control to a typed native-app parameter with optional soft takeover. |
| `control` | `control bind <name> midi <channel> <cc>` | Bind a control to a MIDI Control Change target. |
| `control` | `control get\|set <name> [value]` | Read or set a normalized `0..65535` control value. |
| `control` | `control parameter get\|set <path> [value]` | Read or set an available native parameter in its declared unit. Both commands complete registered parameter paths. |
| `control` | `control unbind <name>` | Remove all target bindings owned by one named control. |
| `control` | `control delete <name>` or `control clear` | Remove one control and its bindings, or remove all controls and bindings. |
| `encoder` | `encoder configure <name> <key> <value>` | Configure PPR, transmission, polarity or filtering for `enc.<name>` velocity feedback. |
| `motor` | `motor configure <name> polarity\|max_drive\|brake <value>` | Configure the generic motor service and `mot.<name>` drive sink while unclaimed. |
| `controller` | `controller list` or `controller status <name>` | Inspect feedback controller configuration, state, output, and errors. |
| `controller` | `controller create <name> pid\|hysteresis` or `controller delete <name>` | Create or remove a named feedback controller. |
| `controller` | `controller configure <name> <key> <value>` | Set gains, setpoint, output limits, direction, timing, or safe output; see [Feedback controllers](controllers.md). |
| `controller` | `controller bind <name> <stream>\|manual parameter:<path>\|pwm:<provider>:<output>\|stream:<sink>` | Select timestamped measurement input and an owned parameter, PWM pulse, or scalar sink output. |
| `controller` | `controller feed <name> <measurement>` | Publish a manual-source measurement acquired now. |
| `controller` | `controller step <name> <measurement> <dt-seconds>` | Calculate output for a stopped controller without writing an actuator. |
| `controller` | `controller manual <name> <output>` or `controller auto <name>` | Select a fixed output or automatic computation. |
| `controller` | `controller tune <name> [noise-floor [points [timeout-ms]]]` | Automatically find motion, measure step responses and validate candidate PID gains without applying them. Starts the worker when needed; component-owned controllers reject tuning. Inspect with `status`, abort with `stop`. |
| `controller` | `controller start\|stop\|reset <name>` | Enable a bound controller, stop and release its output, or reset a stopped instance. |
| `robot` | `robot joint list` or `robot joint status <joint>` | Inspect joints in the optional external robot library. |
| `robot` | `robot model load <file.urdf>` or `robot model unload` | Load a validated URDF model without activating hardware, or release it. |
| `robot` | `robot start` or `robot stop` | Start URDF-declared velocity controllers or release them while retaining the model. Stop before replacing or unloading it. |
| `robot` | `robot model info\|links\|joints\|metadata` | Inspect the resident model and retained SolarOS extension. |
| `robot` | `robot model devices` or `robot model frame <device-or-stream>` | List URDF device/frame bindings or resolve a device or registered stream to its frame. |
| `robot` | `robot model set <joint> <position> [<joint> <position> ...]` | Supply model joint positions as one validated batch. |
| `robot` | `robot model transform <target> <source>` | Query the transform mapping source-frame coordinates into target. |
| `robot` | `robot model point\|vector <target> <source> <x> <y> <z>` | Transform a point or direction; see [Robot models and transforms](robot-models.md). |
| `robot` | `robot joint create <joint> velocity\|servo` | Create an inactive joint without claiming hardware. |
| `robot` | `robot joint configure <joint> <key> <value>` | Configure PPR, gearbox ratio, polarities, limits, timing or control gains. |
| `robot` | `robot joint motor <joint> <motor> <encoder>` | Bind named devices to a velocity joint. |
| `robot` | `robot joint servo <joint> <provider> <output> <min-us> <max-us> <min-rad> <max-rad> [freq-hz]` | Bind a calibrated input-shaft servo output. |
| `robot` | `robot joint command <joint> <target>` | Refresh an joint target in radians/second or radians. |
| `robot` | `robot joint enable\|disable\|close <joint>` | Activate, stop and release, or destroy an joint; see [Robot joints](robot.md). |
| `osc` | `osc bindings` | Inspect named outbound OSC bindings and their live source, value, send, and error state. |
| `osc` | `osc send <host:port> <address> <value> [value ...] [--rate 1..100] [--duration seconds]` | Send one to eight float32 arguments in one UDP message, once or periodically; Ctrl+C stops. No running OSC job is required. |
| `osc` | `osc bind <name> stream <stream> <address> [rate=hz] [delta=value] [send=change\|always]` | Publish one scalar stream as OSC float32 values in its native unit. |
| `osc` | `osc bind <name> stream <event-stream> <address> edge=rising\|falling\|both [rate=hz]` | Publish sampled boolean transitions as OSC int32 `0` or `1`. |
| `osc` | `osc bind <name> control <control> <address> [rate=hz] [send=change\|always]` | Publish one normalized named control as an OSC float32 value from `0.0..1.0`. |
| `osc` | `osc bind <name> receive <scalar-sink> <address> [arg=0..7]` | Map one incoming OSC argument to a scalar sink in its native unit. Several bindings may map one message to multiple streams. See [Open Sound Control](osc.md#incoming-stream-bindings). |
| `osc` | `osc unbind <name>` or `osc clear` | Remove one outbound binding or all outbound bindings. |
| `radio` | `radio` | Open the packet-radio TUI with live status and editable common config. |
| `radio` | `radio scan [name]` | Open the graphical `rfscan` app when included in the firmware. |
| `radio` | `radio status\|list` | List packet radios registered by expansion drivers. |
| `radio` | `radio status <name>` | Show one packet radio, its capabilities, state, and current config. |
| `radio` | `radio config <name> [field value]` | Show or update common packet-radio configuration. |
| `radio` | `radio profile list` | List immutable built-in and persistent user radio profiles. |
| `radio` | `radio profile show <profile>` | Show every setting captured by one profile. |
| `radio` | `radio profile apply <radio> <profile>` | Apply one complete profile to a radio, restoring the prior config if application fails. |
| `radio` | `radio profile save <radio> <profile>` | Save or replace a user profile from the radio's complete current config. |
| `radio` | `radio profile remove <profile>` | Remove a user profile. Built-in profiles are read-only. |
| `meshcore` | `meshcore status` | Show MeshCore identity, radio, packet, delivery, duplicate, memory, and stack state. |
| `meshcore` | `meshcore identity show\|generate\|import\|export` | Inspect or explicitly manage the private MeshCore identity. |
| `meshcore` | `meshcore name [name]` | Show or set the MeshCore-specific advertised name. |
| `meshcore` | `meshcore advert zero\|flood` | Queue a local or explicitly network-wide advert. |
| `meshcore` | `meshcore channel list\|add\|remove\|public` | Join public hashtag channels or manage bounded shared-key groups while the job is stopped. |
| `meshcore` | `meshcore stream list` or `meshcore stream status [port]` | Inspect trusted peer-bound virtual serial ports carried by encrypted MeshCore direct packets. |
| `meshcore` | `meshcore stream create <port> <trusted-endpoint-id>` | Register a reliable MeshCore virtual serial port for one exact trusted endpoint. Configure both peers. |
| `meshcore` | `meshcore stream remove <port>` | Remove an unclaimed MeshCore virtual serial port. |
| `reticulum` | `reticulum status` | Show Reticulum identity, destination, the TCP server and LoRa radio in use, frame, announce, exception, and stack counters. |
| `reticulum` | `reticulum identity show\|generate\|import\|export` | Inspect or explicitly manage the private Reticulum identity. |
| `reticulum` | `reticulum announce` | Announce the SolarOS destination to the connected Reticulum network. |
| `reticulum` | `reticulum announces` | List announces heard from other Reticulum destinations. |
| `reticulum` | `reticulum lxmf status [instance]` | Show each LXMF instance's delivery destination, the number of new peers learned from announces, and message counters. |
| `reticulum` | `reticulum lxmf announce [instance]` | Announce each LXMF instance's delivery destination so peers can reach it. |
| `reticulum` | `reticulum lxmf open <destination-hex>` | Start a conversation with a peer on the first LXMF instance; `messages query` names the instance. |
| `reticulum` | `reticulum lxmf identity generate <instance> [--force]` | Give an LXMF instance a new identity, and so a new address; replacing one that works takes `--force` with the instance disconnected. |
| `reticulum` | `reticulum lxmf sync [instance]` | Collect the messages the propagation node holds for each LXMF instance. |
| `reticulum` | `reticulum lxmf propagation [node <destination-hex>\|auto\|none]` | Show or set the propagation node every LXMF instance uses. None is the default; `auto` sends through the nearest heard but collects from it only when asked. |
| `reticulum` | `reticulum lxmf propagation interval <minutes>\|off` | Set how often messages are collected unasked from the propagation node set. |
| `radio` | `radio state <name> [sleep\|standby\|rx\|tx]` | Show or change radio operating state. |
| `radio` | `radio send <name> <text\|byte...>` | Send one packet. |
| `radio` | `radio recv <name> [timeout-ms]` | Receive one packet and print metadata plus payload. |
| `gnss` | `gnss [list]` | List registered GNSS receivers and their concrete drivers. |
| `gnss` | `gnss status [name]` | Show power, fix, fix type, and satellite state for one logical receiver. |
| `gnss` | `gnss enable [name]` / `gnss disable [name]` | Enable or silence NMEA output on a receiver with recognized software configuration support. Power and UART ownership remain unchanged. |
| `gnss` | `gnss power <on\|off> [name]` | Enable or disable one logical receiver using its driver-specific power control. |
| `gnss` | `gnss fix [name] [timeout-ms]` | Poll one receiver for a position, UTC time, fix type, satellite count, and accuracy. A timeout can be supplied without a receiver name. |
| `modem` | `modem` | Open the modem status and settings TUI. |
| `modem` | `modem list` | List registered cellular modems, concrete drivers, transports, and power, reset, and baud capabilities. |
| `modem` | `modem status [name]` | Read SIM readiness, LTE registration, signal, packet-context, and IP-interface state. |
| `modem` | `modem power <on\|off> [name]` | Switch a modem's optional hardware power line. |
| `modem` | `modem reset [name]` | Reset a supported modem using its reset line or driver-defined power cycle. |
| `modem` | `modem baud [name] [auto\|rate]` | Show or persist an optional serial modem transport rate. `auto` selects the driver's preferred rate. |
| `modem` | `modem profile set [name] --apn <apn> [--dns <ipv4\|auto>] [--ip ipv4\|ipv6\|ipv4v6] [--auth none\|pap\|chap\|auto] [--user <user> --password <password>]` | Validate, apply, and persist a modem-independent cellular profile. |
| `modem` | `modem profile show\|clear [name]` | Inspect a saved profile with its password redacted, or remove it. |
| `modem` | `modem connect\|disconnect [name]` | Bring the saved cellular network connection and PPP interface up or down. |
| `modem` | `modem sim unlock <pin> [name]` | Enter a required SIM PIN without persisting it. |
| `modem` | `modem at <quoted-command> [name] [timeout-ms]` | Send one validated AT command and print the complete response. |
| `can` | `can [list]` | List the attached classic CAN controller and bitrate. See [Classic CAN](hardware.can.md). |
| `can` | `can status <name>` | Show CAN state, queues, and error counters. |
| `can` | `can send <name> <id> <hex-or-> [ext] [rtr]` | Queue a standard, extended, or remote CAN frame with up to eight bytes. |
| `can` | `can recv <name> [timeout-ms]` | Read one CAN frame, waiting at most 1000 ms. |
| `can` | `can recover <name>` / `can start <name>` | Start bus-off recovery, or restart after recovery reaches stopped state. |
| `haptic` | `haptic [list]` | List registered haptic devices, their concrete drivers, and supported effect range. |
| `haptic` | `haptic play <effect> [name]` | Play one numbered effect on a haptic device. |
| `haptic` | `haptic stop [name]` | Stop the active haptic effect. |
| `encoder` | `encoder [list]` | List named encoders, providers, and counting modes. |
| `encoder` | `encoder status <name>` | Read the mode and signed count of one encoder. |
| `encoder` | `encoder read <name>` | Print the signed count without clearing it. |
| `encoder` | `encoder reset <name>` | Set the encoder count to zero. |
| `motor` | `motor [list]` | List registered motor endpoints, drivers, and supported operations. |
| `motor` | `motor status <name>` | Read mode, normalized applied drive, common fault masks and optional driver diagnostics. |
| `motor` | `motor drive <name> <value>` | Apply a normalized signed demand from `-1.0` to `1.0`; zero coasts. |
| `motor` | `motor coast\|brake\|clear <name>` | Coast, brake, or coast and clear fault latches. |
| `charger` | `charger [list]` | List registered battery chargers, concrete drivers, and valid configuration ranges. |
| `charger` | `charger status [name]` | Show charger state, input status, configured limits, and the raw fault byte. |
| `charger` | `charger enable <on\|off> [name]` | Enable or disable charging. |
| `charger` | `charger input-limit <mA> [name]` | Set the input current limit to an advertised, exact step value. |
| `charger` | `charger current <mA> [name]` | Set fast-charge current to an advertised, exact step value. |
| `charger` | `charger voltage <mV> [name]` | Set charge voltage to an advertised, exact step value. |
| `imu` | `imu [list]` | List registered motion sensors, their concrete drivers, and available measurements. |
| `imu` | `imu sample [name] [timeout-ms]` | Read acceleration, angular velocity, and optional orientation from one motion sensor. |
| `nfc` | `nfc [list]` | List registered NFC readers and their concrete drivers. |
| `nfc` | `nfc power <on\|off> [name]` | Enable or disable a reader that has a driver-managed power rail. |
| `nfc` | `nfc scan [name] [timeout-ms]` | Discover one collision-free NFC-A tag and print its UID, ATQA, and SAK. |
| `espnow` | `espnow [status]` | Show ESP-NOW owner, channel, PHY, peers, traffic, drops, conflicts, and last error. |
| `espnow` | `espnow peers\|list` | List persistent configured and volatile learned Link-ID-to-MAC mappings. |
| `espnow` | `espnow peer add <link-id> <mac>` | Save a persistent unicast peer mapping. |
| `espnow` | `espnow peer remove <link-id>` | Remove a configured or learned peer mapping. |
| `link` | `link status\|list` | List active SolarOS Link instances and their queue/protocol counters. |
| `link` | `link status <link>` | Show local ID, transport MTU, queues, acknowledgements, duplicates, CRC errors, and drops. |
| `link` | `link send <link> <broadcast\|destination-id> <text>` | Queue a text message. Unicast requests an acknowledgement. |
| `link` | `link send-binary <link> <broadcast\|destination-id> <byte...>` | Queue a binary message. |
| `link` | `link receive <link> [timeout-ms]` | Remove and print one received message. |
| `link` | `link stream list` | List Link-backed virtual serial ports. |
| `link` | `link stream status [port]` | Show virtual-port peer, connection, queue, traffic, retry, reconnect, and error state. |
| `link` | `link stream create <link> <port> <peer-id>` | Register a reliable peer-bound Link stream as a normal SolarOS byte-stream port. |
| `link` | `link stream remove <port>` | Remove an unclaimed Link stream port. |
| `pocsag` | `pocsag status` | Show detailed status for the POCSAG background receiver. |
| `pocsag` | `pocsag send <radio> <frequency-hz> <baud> <ric> <message> [alpha\|numeric] [normal\|inverted] [function]` | Encode and transmit one POCSAG page. |
| `uart` | `uart [status [bus]]` | Show the default `uart0` or a selected named UART bus. |
| `uart` | `uart baud [bus] [rate]` | Show or set a named UART bus baud rate. |
| `uart` | `uart mode [bus] [raw\|line]` | Show or set a named UART bus service mode. |
| `uart` | `uart write [bus] <text>` | Write text through the default or selected named UART bus. |
| `uart` | `uart read [bus] [ms]` | Read bytes from the default or selected named UART bus. |
| `gpio` | `gpio status` or `gpio list` | List board GPIOs with their pin policy and the line ranges of attached GPIO controllers. |
| `gpio` | `gpio mode <pin\|controller:line> <in\|out> [none\|up\|down]` | Configure a runtime GPIO or a controller line. Pull options depend on the controller. |
| `gpio` | `gpio read <pin\|controller:line>` | Read a runtime GPIO or a controller line. |
| `gpio` | `gpio write <pin\|controller:line> <0\|1>` | Set a runtime GPIO or a controller line to output and drive it high or low. |
| `gpio` | `gpio release <pin>` | Reset a direct GPIO and release its resource claim for a bus or another service. |
| `onewire` | `onewire [status [bus]]` | Show every registered named 1-Wire bus, or one selected bus. |
| `onewire` | `onewire reset <bus\|pin>` | Reset a named bus or direct runtime GPIO and report presence. |
| `onewire` | `onewire scan <bus\|pin>` | Discover and list 1-Wire ROM addresses. |
| `onewire` | `onewire xfer <bus\|pin> <read-len> [byte...]` | Reset, write bytes, then read bytes on a 1-Wire target. |
| `adc` | `adc status` | Show ADC service status. |
| `adc` | `adc read <pin>` | Read an ADC-capable runtime pin. |
| `dpad` | `dpad [status]` | Show ADC D-pad pins, raw values, zones, and calibration thresholds. |
| `dpad` | `dpad calibrate [idle]` | Calibrate the current D-pad idle value. |
| `dpad` | `dpad calibrate reset` | Restore the compiled D-pad calibration. |
| `pwm` | `pwm providers` | List registered PWM controllers. |
| `pwm` | `pwm status` | Show named outputs and their frequency groups. |
| `pwm` | `pwm set <output> <freq-hz> <duty-percent>` | Start PWM on provider:number, or a native GPIO number. |
| `pwm` | `pwm pulse <output> <freq-hz> <pulse-us>` | Command a pulse width in microseconds. |
| `pwm` | `pwm off <output>` | Stop a general PWM output. |
| `servo` | `servo list` | Show names, outputs, enabled state, and owners in a compact list. |
| `servo` | `servo status [name]` | Show calibration, frequency, inversion, and the last accepted command for all servos or one named servo. |
| `servo` | `servo open <name> <output> <min-us> <max-us> <min-rad> <max-rad> [freq-hz [inverted:0\|1]]` | Reserve an output without pulses; see [Servo outputs](servo.md). |
| `servo` | `servo set <name> <angle-rad>` / `servo pulse <name> <pulse-us>` | Command a calibrated angle in radians or a pulse width in microseconds. |
| `servo` | `servo disable <name>` / `servo close <name>` | Stop pulses, retaining or releasing the reservation. |
| `i2c` | `i2c [status [bus]]` | Show every named I2C bus, or one selected bus. |
| `i2c` | `i2c speed [bus] [hz]` | Show or change a named bus clock; defaults to `i2c0` and accepts 1 through 1000000 Hz. |
| `i2c` | `i2c scan [bus]` | Scan a named bus; defaults to `i2c0`. |
| `i2c` | `i2c probe [bus] <addr>` | Probe one address; defaults to `i2c0`. |
| `i2c` | `i2c read [bus] <addr> <reg> [len]` | Read register bytes; defaults to `i2c0`. |
| `i2c` | `i2c write [bus] <addr> <reg> <byte...>` | Write register bytes; defaults to `i2c0`. |
| `spi` | `spi [status [bus]]` | Show every named SPI bus, or one selected bus. |
| `spi` | `spi xfer <bus> <cs> <mode> <hz> <byte...>` | Full-duplex transfer over a named SPI bus. |
| `spi` | `spi read <bus> <cs> <mode> <hz> <len> [fill]` | Read bytes over a named SPI bus. |
| `spi` | `spi write <bus> <cs> <mode> <hz> <byte...>` | Write bytes over a named SPI bus. |
| `date` | `date [YYYY-MM-DD]` | Show or set the local date. |
| `time` | `time [HH:MM[:SS]]` | Show or set the local time. |
| `temperature` | `temperature [list\|sensor]` | List temperature providers or read the default or named sensor. |
| `humidity` | `humidity [list\|sensor]` | List humidity providers or read the default or named sensor. |

Board-specific connector resources, runtime GPIO policy, named buses, leases,
and attachment examples are documented in [Expansion Ports](expansion.md).
Use `expansion status` and `gpio list` for the authoritative view on a running
device.

The `onewire` command accepts a registered bus name or any runtime-accessible
GPIO. `onewire status` discovers named buses, while the numeric form preserves
the direct-pin workflow. Every `xfer` starts with a 1-Wire reset, writes the
supplied bytes, and then reads `read-len` bytes. For example,
`onewire xfer 1 9 0xcc 0xbe` issues Skip ROM and Read Scratchpad, then reads a
nine-byte scratchpad. The equivalent named form starts with
`onewire xfer onewire0`. ROM address bytes supplied to `xfer` use
least-significant-byte-first wire order. The service enables the ESP32 internal
pull-up, but a 4.7 kohm external pull-up from the data line to 3.3 V is strongly
recommended. The internal pull-up is not a parasite-power supply.

Physical displays are listed by `display list`. A built-in board panel registers
as a board display target such as `display0`; an expansion display driver stays
in `expansion drivers` as attachable hardware and registers a display target
after it is attached. The built-in board panel is not an expansion driver.
`display list` includes the current owner when a target is claimed. `display
test <target>` claims the target while it draws a visible frame/test pattern,
then releases it. `display mode <target>` lists driver-specific display
settings for supported display drivers; `display mode <target> <mode>` applies
one setting.

`display relax` runs black/white recovery on the first registered display that
supports it for 1 second. It reports an error if no display supports recovery.
`display relax display0` runs recovery for 60 seconds. Supply a
duration from 1 to 86400 seconds, for example `display relax display0 3600` for
one hour. It alternates solid black and white using synchronous native full
refreshes, with up to one second of hold after each refresh. It completes a
black/white pair when the time expires; a hardware refresh can extend the run
beyond the requested duration. The app-exit key (normally `Ctrl+]`), `Ctrl+C`,
or Escape stops it between refreshes. The command returns to the shell after
restoring the saved image and previous refresh mode, including pulse tuning.
Sleep and shutdown interrupt recovery before the power transition.

Recovery is available on all built-in EPD drivers: every SSD1683 profile,
SSD1685, SSD1677, UC8179, and UC8279, including the X4 display wrapper and
runtime-attached panels. LCD, RLCD, and other display types return unsupported.
It claims the whole physical target; close apps
or remove layouts that own it first. A display-shell session can recover its
own target without closing that session. Ordinary presentation and pulse scans
are suspended during recovery. Completion reports black/white cycles, not a
measurement of ghost removal; inspect the physical panel afterward.

`display join wall0 --horizontal display0 lcd0` claims two to four backing
targets and registers `wall0` as one logical target. Horizontal joins place
targets from left to right; vertical joins place them from top to bottom. The
largest cross-axis dimension defines the logical canvas and unused backing
area is cleared. `display split display0 --horizontal left0 right0` claims one
backing target and registers two equal logical viewports. On a 792x272
CrowPanel this creates two 396x272 targets. Each viewport has its own display
buffer, terminal profile, session ownership, and frame-export surface; updating
one viewport preserves the other.

Layouts are runtime-only and are shown by `display layouts`. Backing targets
remain visible in `display list` with an owner such as
`display-layout:display0`, while logical targets have source `layout` and role
`joined` or `viewport`. Layout targets work with normal commands such as
`session create shell left0` and `session create files right0`. A layout cannot
use another layout as backing, does not scale content, and cannot be removed
while any logical target is owned or exported. When the built-in display shell
creates a split, session 0 automatically moves to the first viewport; when it
creates a join containing its current display, it moves to the joined target.
Removing that layout moves session 0 back to its original board display. Shell
state and scrollback are preserved while terminal geometry is recalculated for
the new target. Layout updates are coalesced and backing targets are refreshed
sequentially, which is especially important for e-paper panels. `display
unjoin wall0` and `display unsplit display0` release the backing targets.

With `power=auto`, the built-in ST7305 path uses the normal power
profile before writing changed frame content and switches to the paired `lpm`
profile after the frame has been idle for the configured driver debounce, or
immediately when a present pass finds no changed pixels. The default ST7305
idle debounce is 1000 ms. The advanced
`display mode <target> idle-lpm-ms=<ms>` driver option updates it at runtime
and persists it in the ST7305 NVS namespace. ST7305 tuning options also live on
this driver-specific mode surface: `power=<auto|hpm|lpm>` selects automatic
idle switching or a forced power mode, `inverted=<on|off>` selects panel
inversion, `lpm-hz=<0.25|0.5|1|2|4|8>` changes the controller's LPM frame-rate
field, and `hpm-hz=<16|25.5|32|51>` changes the controller's HPM frame-rate
field. These driver values are stored in NVS when changed. The ST7305
`inverted=` setting controls panel polarity and remains independent of the
theme colors selected with `setterm foreground` and `setterm background`.
On SSD1683 board and expansion targets, `refresh=auto` starts with a full
waveform and skips unchanged frames. Waveshare V2 expansion targets use the
changed framebuffer rectangle and the controller's partial-window waveform,
with a full cleanup after every 19 partial updates. The Elecrow 5.79-inch dual
controller transfers both RAM halves with its `0xDC` partial waveform after the
initial cleanup and does not schedule periodic full refreshes. `refresh=fast`
forces a fast full-frame waveform and `refresh=full` forces the full cleanup
waveform on every changed frame. `refresh=pulse` selects Fastwave on
single-controller and dual-controller SSD1683 panels.

SSD1685 targets default to asynchronous `refresh=pulse` and also provide
factory `refresh=auto|partial|full` modes. In auto mode,
`cleanup-every=<1..128>` sets the number of partial updates before a full OTP
cleanup (default 64). `refresh=partial` bypasses periodic cleanup;
`refresh=fast` is an alias for it.

SSD2677 Sticky V2 starts in asynchronous `refresh=pulse` / `waveform=fastwave`
with its own 535-byte RAM waveform, shared pixel budgets, background settling,
and adaptive native cleanup. Defaults are `drive-cycles=8`, `pulse-frames=4`,
`waveform-fr=5`, `pulse-period=auto`, `pulse-power=hold`, and
`cleanup-every=64`. Pulse tuning follows SSD1677, except `waveform-fr` accepts
1..5 (25, 50, 65, 75, 85 Hz). `pulse-frames` and `drive-cycles` accept 1..32.
`pulse-scan=sync` waits for settling; `pulse-scan=async` coalesces new targets
and continues settling after the application stops painting.

SSD2677 also exposes native `refresh=auto|fast|partial|full` and `waveform=otp`.
`refresh=partial` sends a full-frame old/new differential image using factory
scan timing. `refresh=fast` uses an 85 Hz scan rate for partial updates. Auto
and fast modes perform a full cleanup after 19 changed partial updates;
explicit partial mode bypasses periodic cleanup. Full refreshes retain factory
scan timing and also restore the baseline after errors,
sleep, or display recovery. Sticky identifies its controller at startup;
`display list` reports the selected SSD1677 or SSD2677 driver. SSD2677 mode output
includes the SPI rate and last refresh, transfer, and drive times in microseconds.

SSD1677 also provides `refresh=pulse` / `waveform=fastwave`, with native
`refresh=auto|partial|full` and `refresh=fast` as an alias for partial.
Sticky SSD1677 (`panel=1`) starts in asynchronous pulse mode at 20 MHz; other SSD1677
profiles start in native auto mode. The Sticky panel profile uses the
manufacturer's Mode 1 OTP waveform with identical monochrome data in both RAM
planes for full cleanup. Generic profiles retain their differential full-frame
sequence. Pulse mode uses the controller's 105-byte LUT,
nominal vendor voltages, and neutral masks for settled pixels. Pulse defaults
are asynchronous, hardware completion pacing, five drive cycles on Sticky
(three on other profiles), eight scan
frames, `waveform-fr=8`, retained supplies during settling, and adaptive cleanup
with baseline 64. `waveform-fr=<1..8>` selects a nibble repeated across its
five frame-rate bytes. It supports `pulse-period=<auto,67..1000>`,
`pulse-spi-khz=<100..20000>`, `pulse-power=<cycle,hold>`, and
`invert=<false,true>`; it retains the native booster ramp. `waveform=otp`
restores native auto. Pulse memory is allocated in PSRAM on demand.

IT8951 targets expose separate runtime SPI clocks through
`spi-khz=<100..20000>` for writes and `spi-read-khz=<100..20000>` for reads.
The E1003 defaults to 20000 kHz writes and 10000 kHz reads. An attachment's `clock`
selects writes; reads and initial controller setup use at most 10000 kHz.
For example, `display mode display0 spi-khz=10000` lowers writes while retaining
the read clock. Overrides take effect on the next transfer and are not saved.
Mode output reports
the last actual write/read clocks as `spi` and `read-spi`, and requested
write/read clocks as `spi-target`. It also reports cumulative refresh `errors`,
controller `resets` (including startup), and `last-error`. Resetting the display
after a failed transfer does not clear these counters.

IT8951 accepts `grayscale=2|4|16`; four levels are the default. For example,
`display mode display0 grayscale=2` switches to compact 1-bit retained images
with ordered 4x4 dithering. Each native image uses 328536 bytes, saving 985608
PSRAM bytes compared with the 4-bit image used by the four- and sixteen-level
modes. Asynchronous graphics uses both a retained and a pending image, saving
1971216 bytes in total. Monochrome text uses the same compact queue, saving
1634248 bytes compared with four- or sixteen-level text presentation.
New graphics sessions use a compact monochrome canvas;
`view` uses grayscale decoding and avoids INDEX8/RGB565 rendering buffers.
Close and reopen existing apps after switching to release their old working
buffers. Native apps can use the optional packed monochrome video API. Mode output
reports `storage-bpp` and `image-bytes`; transfer `bpp` can already be 1 for a
binary image in any grayscale mode. Switching modes reallocates storage when
needed, waits for the current refresh, and redraws the terminal. If allocation
fails, the previous mode and accepted frame remain usable. This setting is
runtime-only.

All built-in EPD profiles accept `cleanup-interval=<0..86400>` in seconds.
Zero preserves the profile's normal cleanup policy. A nonzero value selects
timed routine cleanup; `cleanup-interval=3600` requests an hourly interval.
Cleanup runs on the next changed image after the deadline, so an idle image,
duplicate presentation or padded framebuffer bits cannot cause a timed flash.
Initialization, encoding changes, errors and explicit full refreshes still
establish a native baseline immediately. Native partial modes keep their
profile-specific bypass behavior. Longer intervals need optical validation on
the actual panel. Mode output reports the interval, completed cleanup count,
and last cleanup reason. This setting is runtime-only.

Pulse-capable profiles share the following controls through
`display mode <target> <option>`; use one option per command:

| Option | Meaning |
| --- | --- |
| `drive-cycles=1..32` | Base successful activations per changed pixel. |
| `pulse-frames=1..32` or `changed-drive-frames=1..32` | Waveform scan frames per activation. |
| `black-redrives=0..31`, `white-redrives=0..31` | Extra activations after a pixel changes to that color; both default to zero. |
| `waveform-fr=1..12` | Panel-specific frame-rate code; some profiles accept a narrower range. |
| `cleanup-every=1..128` | Native cleanup baseline. |
| `cleanup-policy=adaptive` | Clean at peak per-pixel exposure or four times the changed-image baseline. |
| `cleanup-policy=fixed` | Clean every `cleanup-every` changed images. |
| `pulse-scan=async` or `sync` | Background settling or complete settling before returning. |
| `pulse-period=auto` | Default: take the latest target after actual hardware completion. Mode output reports period 0. |
| `pulse-period=10..1000` | Optional minimum interval between new images. Dual SSD1683, green-sticker, SSD1677, SSD2677 and SSD1685 require at least 67 ms for an explicit limit. |
| `pulse-power=hold` or `cycle` | Retain supplies during settling or cycle them between drives. |
| `pulse-ramp=normal` or `fast` | Booster startup duration where supported. |
| `pulse-spi-khz=100..20000` | Pulse-only SPI override; SSD1685 is limited to 10000 kHz. |

The common policy supports dual-SSD1683 CrowPanel 5.79/SolarWriter, CrowPanel
4.2 green-sticker UC8276, Waveshare 4.2 V2/revision 2.2, SSD1677, Sticky V2
SSD2677, and GDEY029T71H SSD1685. Native-only panels reject pulse controls.
The maximum drive budget is `drive-cycles` plus the target color's extra
redrives. Identical images never refill it; a reversal replaces the remaining
direction. Settled pixels return to HOLD. White reinforcement is disabled by
default and additional redrives need panel-specific optical calibration.

Asynchronous presentation coalesces queued images and accepts a newer target
between physical drives. Settling runs as BUSY permits, independently of any
explicit new-image interval. Duplicate images consume no image slots and do
not age cleanup. Adaptive cleanup counts actual successful drives, with a
limit of `cleanup-every * (drive-cycles + max(black-redrives, white-redrives))`;
these counters estimate exposure, not measured ghosting. At a limit the worker
cleans without waiting for another presentation.

Mode output separates distinct `frame-count`/`frame-interval-us` from physical
`scan-count`/`scan-interval-us`, and reports `pulse-transfer-us` and
`pulse-busy-us` separately. Requested cadence does not guarantee optical settling.
Panel presets, waveform constraints and native fallback behavior are described
under [SolarWriter](boards.md#solarwriter), [CrowPanel 4.2](boards.md#elecrow-crowpanel-esp32-s3-4-2-inch-e-paper),
[Waveshare 4G E-paper](boards.md#waveshare-4g-e-paper),
[Sticky](boards.md#seeed-studio-reterminal-sticky), and
[SSD1685](expansion.reference.md#gdey029t71h-e-paper-ssd1685).

Packet radio devices are datagram endpoints registered by expansion drivers, not
byte-stream ports. The common radio layer preserves packet metadata such as RSSI
and optional source/destination IDs. Radio frequency values are Hz by default
and also accept `k`, `kHz`, `M`, and `MHz` suffixes:

```text
radio status radio0
radio config radio0 frequency 433MHz
radio config radio0 modulation gfsk
radio send radio0 hello
radio recv radio0 5000
```

`rx-gain` controls receiver gain policy. `radio status <name>` lists the modes
supported by that radio; the radio TUI's `rx gain` row cycles through those
choices with Left/Right. Changes leave the radio in standby, like other radio
configuration changes.

| Driver | RX gain modes | Default |
| --- | --- | --- |
| SX1262 | `power-saving`, `boosted` | `power-saving` |
| RFM95W | `power-saving`, `boosted` | `boosted` |
| RFM69 / RFM69H | `auto`, `g1` through `g6` | `auto` |

```text
radio config radio0 rx-gain boosted
radio state radio0 rx
```

On SX1262 and RFM95W, `boosted` enables the higher-current RX/LNA mode;
`power-saving` disables that boost. Automatic gain control remains active.
On RFM69, `auto` enables AGC; `g1` selects maximum LNA gain and `g2` through
`g6` reduce it by 6, 12, 24, 36, and 48 dB respectively. Fixed gain can reduce
the receiver's ability to handle strong signals. These settings are not
transmit power or a common numeric gain scale across radio families.
`default` restores the driver's default policy. Unsupported modes are rejected.

Profiles avoid partially reconfiguring one end while copying a list of fields.
`lora-eu868`, `gfsk-eu868`, and `ook-eu868` are built in. Up to eight user
profiles, including RX gain, are saved in mounted-storage settings and consume
no idle profile cache. Existing profiles without RX gain use the driver's
default:

```text
radio profile list
radio profile apply radio0 lora-eu868
radio config radio0 sf 9
radio profile save radio0 lora-sf9
radio profile show lora-sf9
radio profile remove lora-sf9
```

Like `radio config`, applying a profile leaves the radio in driver standby. If
the driver rejects a setting, SolarOS attempts to restore the complete prior
configuration and operating state. A profile does not bypass the driver's
supported frequency, modulation, power, or packet-size checks. The operator
remains responsible for regional frequency, transmit-power, and duty-cycle
rules.

RFM95W radios support FSK, GFSK, MSK, GMSK, OOK, and LoRa. LoRa additionally
uses `bandwidth`, `sf`, and `coding-rate`. For an RFM95W using the common
868 MHz profile:

```text
radio config radio0 frequency 868MHz
radio config radio0 bandwidth 125000
radio config radio0 sf 7
radio config radio0 coding-rate 4/5
```

`variable=on` selects the normal explicit LoRa header. `variable=off` selects
implicit-header mode and requires the configured `length` to match on both
ends. SF6 requires implicit-header mode.

FSK-family and OOK modes use `bitrate`, `deviation`, and a single-side
`bandwidth`. MSK and GMSK derive deviation as one quarter of bitrate; GFSK and
GMSK use Gaussian BT=1.0 shaping. RFM95W FSK/OOK packets contain at most 64
payload bytes, while fixed length zero enables the unlimited FIFO-stream mode.

The POCSAG job configures an attached packet radio for one paging channel,
filters addresses to one RIC, corrects up to two bad bits per BCH codeword, and
publishes decoded pages to the universal inbox. Consecutive POCSAG batches are
kept in one message. For the 448.425 MHz test channel:

```text
job start pocsag radio 448425000 1200 1841525 alpha
pocsag status
inbox list unread
```

Use `inverted` as the final argument if the transmitter and receiver use
opposite FSK mark/space polarity. Stopping the job restores the radio's previous
configuration and state.

To transmit a page, stop the receiver when it uses the same half-duplex radio,
then send the message. Alphanumeric pages default to function 3; numeric pages
default to function 0. The optional final argument selects function 0 through 3.
The previous radio configuration and state are restored after transmission.

```text
job stop pocsag
pocsag send radio 448425000 1200 1841525 "SolarOS calling" alpha inverted
```

## Quick reference

Run `board` to identify the board and `expansion status` to inspect buses and
attached devices. Use `time` to show or set the system clock and `rtc` to
inspect or configure the hardware clock's alarms and timers.
