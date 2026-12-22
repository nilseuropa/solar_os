# SolarOS Changelog

## [Unreleased]

- Fixed the plumb consumer's claim rename missing its NUL terminator, which
  made every dispatch fail with an invalid target path before any verdict was
  logged. The plumb service test now validates filesystem paths and covers the
  full producer → signal → dispatch → stage chain end to end.

- Added the Plumb dispatcher as an opt-in package: programs route open
  requests to each other by writing a small text message to
  `/.plumb/drop`, and the shell service resolves destinations through
  `/.plumb/routes` and `/.plumb/targets` — by
  explicit `to:` address, URI scheme, or file extension — and stages the
  request as an `open` file into the target's data directory (or launches it
  with command-line arguments for targets without the open-file convention).
  The shell `plumb` command wraps the same contract with `id` nonce
  correlation and honest failure reports (`plumb: not available`, `no
  handler for`, `is running (open files unsupported)`). Demonstrators:
  the web browser opens the current page source in the editor with
  Ctrl+U, and the pager hands the viewed file to the editor with `v` at
  the line the pager is showing (`edit` accepts an optional
  `+LINE:COL|+CURSOR` position from plumb) — both report the dispatch
  outcome in their status line via nonce correlation. Uxn ROMs speak the
  identical contract: writes to the synthesized write-only `sys/plumb`
  file are consumed between VM events and staged into the host drop
  under the ROM's slug, with workspace-rooted path translation and
  containment enforced by the module; installed ROM slugs
  (`<volume>/sys/app/<slug>/<slug>.rom`, the Volvelle install convention)
  are plumb targets launched with workspace-relative argv deep links.
  Default routes (`.md`/`.txt` to `edit`, `.log` to `less`,
  `.epub` to `reader`) and targets are seeded on first start
  when the operator has not created `/.plumb/routes` or
  `/.plumb/targets`; the seeded `edit` target registers its data
  directory as the open-file convention, so builds without the
  dispatcher package deliver the same handoff through direct staging.
  The consumer runs at 1 Hz — or immediately after a
  producer posts — and pulses: one stat of the drop directory and the
  two routing tables per tick, draining only when one moved, a producer
  nudged, or a 30 s fallback elapsed. Tables, drop text, parsed message,
  The consumer pulses on filesystem change and user presence: one
  second while the user is active, backing off per quiet observation to
  a cap set by the power profile (30 s on `performance` up to 5 minutes
  on `lowpower`), skipped entirely while suspended — the idle cost is a
  few stat calls per capped interval. Tables, drop text, parsed message,
  Native apps and Uxn ROMs signal the dispatcher through the new
  `plumb` native service (`post` stages the drop message and wakes the
  consumer), so the dispatcher sleeps between signalled requests — the
  wake path drains synchronously in the shell runtime's next pass and
  launches the target right away. A directory watcher for unsignalled
  writers stays a separately enabled opt-in. Tables, drop text, parsed message,
  and the open-request scratch live in the dispatcher state rather than
  the task stack. See `doc/design/plumb.md`.

## 4.x

- **4.19.8** — 2026-12-18 — Added Synth harmony and arpeggiator, improved
  preset selection, and enabled rotary navigation on Solar Synth and
  SolarTerm LTE. Added Waveshare ESP32-S3-CAM V1.1 support, software JPEG
  encoding for raw-only DVP sensors, and RGB565 capture on supported cameras.
  Added CH32V003 GPIO expansion and support for codec amplifiers wired to
  expander pins. Improved ILI9488 color updates and SSD1677 pulse refresh.
  The ThinkNode M9 keypad gains app shortcuts and editing commands. Notes
  accepts UTF-8 input and rejects files it cannot load in full. Writer keeps
  cursor restoration and text clipping on UTF-8 character boundaries.
  LiveScript supports touch input and lets apps opt into suspend and resume.
  Package management stays available offline after a firmware update.
  Playground removes superseded runtime copies after an app update. Fixed
  crashes in some Playground C terminal apps and restored native terminal
  access in port shells.
- **4.19.7** — 2026-12-15 — Added Uxn for ESP32-S3 devices with PSRAM.
  Run Varvara 79K ROMs with keyboard and pointer input in `uxn`, open `.rom`
  files from Files, or run console ROMs with `uxncli`. Added Solar Synth board
  support with a touchscreen, stereo DAC, and MIDI I/O. Messages can set up
  and start Reticulum connections over TCP or LoRa. QEMU display targets can
  run without a desktop window and accept input through QMP. Agent now sees
  all installed tools allowed for the current request. Fixed LiveScript
  output routing. Port shell closures can be retried after a driver error.
- **4.19.6** — 2026-12-13 — Added the Polish Programmer keyboard layout and
  improved UTF-8 editing and case-insensitive Find in Edit and Writer. Fixed
  UTF-8 cursor movement and deletion in the shell, along with crashes during
  shell scripts and command completion. Network apps can use the active
  uplink with Wi-Fi off. BLE keyboard pairing shows progress and passkeys.
  Restored Python BLE HID access. Messages can add LXMF identities from its
  instance menu. Added custom signed native-module repositories
  through `pkg source`. Fixed Agent tool calls with models that require a
  single system message at the start of the conversation.
- **4.19.5** — 2026-12-11 — Playground now shows progress for catalog
  refreshes and app installations, including on-device C builds. Press `Esc`
  to cancel a refresh or installation in progress. Fixed crashes when loading
  the local catalog or confirming an app uninstall.
- **4.19.4** — 2026-12-09 — Added Reticulum as an optional module with
  LXMF messaging in Chat over TCP or LoRa and message delivery via
  propagation nodes. MeshCore moves to an installable ESP32-S3 module
  for radio and BLE companion messaging and streams. Playground can build
  C projects during installation on ESP32-S3 devices with PSRAM and a
  C compiler.
- **4.19.3** — 2026-12-07 — Added support for the optional LiveScript module
  on ESP32-S3 boards with PSRAM, with command completion, `.sc` highlighting
  in `edit`, and downloadable Playground scripts. Added MCP23017 GPIO
  expansion and TAB5 navigation keys. Arrow keys now cross EPUB chapter
  boundaries, and messaging state stays
  on the selected storage volume. Fixed VPlay stalls, immediate wake after
  shutdown, Sticky touch startup, and pulse-controlled backlights. Improved
  T-Deck Plus trackball and USB behavior in Battery mode, added speaker-key
  mute, and made the Grove UART detachable.
- **4.19.2** — 2026-12-02 — Includes Seeed Studio reTerminal E1001 support.
  Email now opens full messages and sends mail over SMTP. Added compact
  app layouts and 5×3 and 7×5 terminal fonts for small displays. Foreground
  and background theme settings now apply to 1-bit displays.
  Added recursive folder copies with `cp -r` and restored Web launch
  without a URL. `df`, `mem`, and `top` keep report rows on one line.
  Added `audio boost`, PWM backlight control, and MCP23017 keyboard
  matrices. SX1262 supports passive crystals and separate receive-enable lines.
  Fixed WireGuard DNS on split tunnels, TAB5 key loss during I²C interruptions,
  and FuncGen keyboard navigation. Raised the ADC charging threshold to
  reduce false charger indications.
- **4.19.1** — 2026-11-30 — Improved SSD1683 Fastwave refresh and enabled it
  by default on preliminary SolarTerm LTE, which also gains rotary navigation and
  system key support. The status bar shows active LTE, and uplink priority
  changes take effect immediately. Modem startup and built-in IMU and GNSS
  setup run in the background. With multiple saved profiles, `wifi on` and
  `wifi connect` without an SSID choose the strongest visible saved network.
  Fixed the Wi-Fi pane divider persisting across views. Added
  `setterm show_splash` for power-state screens and `python --headless` for
  shell scripts. Long display-shell commands keep the interface responsive.
- **4.19.0** — 2026-11-27 — Native modules can now access more SolarOS
  services through a shared system interface. Added a minimal Core firmware
  profile and a slimmer Classic profile that keeps Python. Fixed rendering
  in file browsers, popups, and the on-screen keyboard.
- **4.18.5** — Added Seeed Studio reTerminal E1001 support
  with its 7.5-inch monochrome e-paper display, microSD, microphone, buzzer,
  battery and charger monitoring, RTC, and temperature/humidity sensor.
- **4.18.4** — 2026-11-24 — Added `pkg update` and `pkg upgrade` for
  checking and updating installed native modules. Added ILI9488 SPI display
  and XPT2046 resistive touch support. Fixed expansion touch polling and
  terminal colors on attached displays, with clearer errors for missing
  display targets. Added separate monochrome and RGB565 color QEMU profiles
  with desktop zoom. Synth now has touch and pointer controls, an on-screen
  tab selector, and a live oscilloscope. Files, FTP and SFTP now use Midnight
  Commander-style filename quick search. Improved split-display speed,
  enabled Game Boy in split panes, and fixed keyboard focus switching and
  focus labels that remained visible after releasing Alt.
- **4.18.3** — 2026-11-23 — Improved Web with an editable address bar,
  Back, Forward, Reload/Stop and Go controls, touch and pointer navigation,
  and `Ctrl++`/`Ctrl+-` text zoom while editing fields. Web can now open without
  a URL.
  Added compact battery reports, detailed discharge statistics, saved runtime
  estimates, and charging detection from voltage changes when hardware status
  is unavailable. Improved reTerminal E1003 display speed and IT8951 sleep
  handling; added an optional two-level monochrome mode and reduced display
  and Mac video memory use. Fixed delayed or broken telnet navigation keys.
  Expanded the C SDK headers supplied with installed native libraries,
  including Robot, Emotion, ESP-DL and Himax.
- **4.18.2** — 2026-11-20 — Added headless and display QEMU targets for
  running SolarOS on a computer, with a serial console, shared host-directory
  storage, and audio playback. The display target adds keyboard, touch and
  mouse input, and networking. Added a Commodore 64 native app for ESP32-S3
  boards with graphics and PSRAM, including built-in BASIC ROMs, PRG loading,
  joystick controls, and SID audio. Fixed the default ST7789 display size to
  320x240. Battery monitoring now uses hardware power-source status when
  available and avoids low-voltage sleep or shutdown while external power is
  present.
- **4.18.1** — 2026-11-19 — Added Ukrainian, French and Romanian keyboard
  layouts, dead-key composition, and Ctrl+Space switching between saved layouts,
  with the active layout shown in the status bar. Improved UTF-8 text input and
  rendering in Writer and the display shell. Added loadable Cyrillic and
  extended Latin font packs for characters missing from the built-in fonts.
  E-paper cursors now default to a steady block; fixed paging in terminal
  settings. Added the optional AOgmaNeo online learning library for ESP32-S3
  boards with executable PSRAM, with C, Python and Lua APIs for sequence
  prediction, reinforcement learning, and image encoding and reconstruction.
  Improved T-Deck Plus startup, documentation catalog loading, and message
  history restoration speed. Fixed numbered list rendering and preservation in
  Writer and Reader, and improved NTP synchronization when packets are lost.
  Added a third source keymap layer with named layer selectors, `fn` mappings
  and a `layer` field on `layer_tap` entries. The standard LilyGO T-LoRa-Pager
  profile is unchanged; an opt-in `keymaps/overrides/lilygo-pager-custom.json`
  moves symbols to the yellow key and adds a Space-held navigation layer with
  HJKL arrows, Home/End, Tab, Left Alt, parentheses, pipe, Delete and Escape.
- **4.18.0** — 2026-11-17 — Added on-device C compilation for ESP32-S3
  boards with PSRAM, including multi-file projects, installed library headers,
  SDK browsing and header export. The compiler is included in the full flavor
  and available as an optional firmware feature or installable package.
  The editor now highlights C source files and headers.
  Added Seeed Studio SenseCAP Watcher support with its round touchscreen,
  wheel, Himax camera, microphone and speaker, microSD, RTC, and battery
  monitoring. Watcher starts its shell on the display, supports BLE keyboards
  and wheel-button wake, and leaves native USB off so expansion GPIO19/20
  remain free. Added reusable PCA9535 GPIO expander, SPD2010 display/touch,
  and ES7243/ES7243E microphone drivers. Added Photo with a live viewfinder,
  JPEG capture from cameras or RTSP sources, and fullscreen operation; fixed
  captured photo colors in View. Agent now accepts image questions from files,
  camera streams, RTSP and pipeline results.
  Added Python and Lua Agent APIs for text, images, and stored WAV/MP3 audio
  questions, provider settings, and saved conversations. Audio input uses an
  audio-capable Chat Completions model. Added Himax model programming, slot
  selection, persistent slot inventory, and camera-bound inference pipelines.
  Zoo now organizes models by target and supports offline inventory management.
  USB mode switching now includes an off mode that releases exposed data pins
  for general I/O. Fixed native USB serial enumeration when restoring device
  mode. Improved full-panel media and emotion rendering, SPD2010 refresh
  performance, and Python cleanup during cancellation. Reduced memory use
  during shell completion and after closing port shells.
- **4.17.12** — 2026-11-13 — Added Seeed Studio reTerminal E1003 support
  with its 10.3-inch grayscale e-paper display, touch, microSD, microphone,
  buzzer, battery and charger monitoring, RTC, and temperature/humidity sensor.
  Added M5Stack Paper Mono support with e-paper, touch, frontlight, LoRa, NFC,
  RTC, IMU, microSD, microphone, buzzer, battery and charger. Long-pressing
  Button B shuts Paper Mono down cleanly. Improved Fastwave e-paper
  responsiveness with automatic refresh pacing, black and white redrive controls, and
  optional timed cleanup. E1003 graphics refreshes now run in the background
  and avoid redundant full refreshes when switching between terminal and
  graphics. Added TLS 1.3 support for HTTPS clients. Fixed saved profiles and
  history not loading from built-in SPI microSD cards at startup. Storage now
  clearly identifies unrecognized internal flash filesystems, and Messages
  explains sends refused for untrusted or blocked contacts. Fixed SX1262 LoRa
  low-data-rate optimization and reception after fast tuning; added a manual
  low-data-rate optimization setting. PDM microphones with power control now
  power down when idle.
- **4.17.11** — 2026-11-13 — Added Git version control for small projects,
  with SSH authentication, anonymous HTTPS cloning, branches, diffs and remote
  synchronization. Git shows live progress and uses less internal RAM. New SSH
  keys default to 3072-bit RSA. Fixed PS/2 keyboard job startup.
- **4.17.10** — 2026-11-11 — Added USB hub support, report-protocol
  keyboards, and USB serial connections for CDC-ACM, Espressif native USB,
  CP210x, and CH340/CH341 devices. Flash can now program ESP boards over USB
  serial and cache firmware on mounted SD cards or USB drives; fixed USB
  programming timeouts. Enabled the Freenove 4.0-inch onboard RGB LED as
  `pixels0`, and expanded the I/O app's Pins view to show onboard pin ownership.
  Improved Wi-Fi reliability during video capture on GOOUUU ESP32-S3CAM;
  cameras no longer remain active after shutdown or a failed start. Fixed
  SolarWriter USB host startup and automatic USB peripheral power switching.
  Reduced internal RAM use on SolarWriter, CrowPanel, SolarTerm and supported
  color and e-paper display boards, leaving more memory available for apps.
- **4.17.9** — 2026-11-10 — Expanded USB host support to ESP32-S3 targets
  with accessible native USB data lines. Added one FAT12/16/32 USB flash or
  UFI/CBI floppy drive at `/usb0`, with automatic mounting, removable-media
  detection, and safe unmounting. Shell path completion now includes mounted
  volume roots such as `/usb0/`. External 5 V peripheral power is required.
  Player, WebRadio, VPlay, and RTSP now share M3U/M3U8 playlists; existing Player
  and WebRadio lists migrate automatically. VPlay and RTSP add saved playlists,
  in-app entry management, and Tab navigation; launching either without arguments
  opens its playlist. RTSP adds local live pause, and WebRadio advances after
  finite MP3 playback. All four players save their own volume on exit; Player
  and WebRadio also restore their visualization. Added reusable ICS-43432 audio
  expansion support and updated SolarWriter for its v0.1 I/O board, including
  microphone, shared line/speaker output, battery gauge, RTC, and audio power
  enabled by default. Writerdeck now omits the screen keyboard, Bridge/DAQ,
  IRC, legacy gateway services, and speech synthesis. Refreshed the user manuals.
- **4.17.8** — 2026-11-08 — Added GPIO matrix keyboard and GC9A01 SPI
  display expansion support. Added runtime USB host mode for keyboards,
  relative mice and standard HID joysticks/gamepads on SolarTerm and ESP32-S3
  DevKitC-1 N16R8, with external 5 V peripheral power. Added mouse and joystick
  report descriptor decoding and USB device/protocol diagnostics. Game Boy now
  automatically detects joysticks and supports axes, hats and buttons with a
  stick dead zone and hot-plug handling. Reduced USB host internal SRAM use
  by 5.4 KiB by moving HID state to PSRAM. Fixed SDK allocation fallback to
  prefer managed PSRAM before consuming internal SRAM.
- **4.17.7** — 2026-11-07 — Added MPU6050 expansion support and shared
  IMU streams with timestamped, multi-axis `stream echo` output. Added URDF
  device-to-frame bindings with shell and Python/Lua lookups. Robot model
  transforms now follow live encoder feedback for continuous joints. The
  package manager now opens a saved signed catalog, groups modules into
  folders, and shows confirmation, progress and result popups. Added
  `osc send` for one to eight numeric values in a single message, with
  optional periodic sending. Added SSD1680 expansion support for 122x250
  monochrome e-paper displays with rotation, partial/full refresh and automatic
  cleanup. Fixed manual tables to preserve command alternatives and wrap long
  cell text. Added global CLI/TUI cursor settings with block or underscore
  shapes and blinking or steady modes; the default is a blinking block.
- **4.17.6** — 2026-11-06 — Added URDF robot models, transform queries,
  hardware bindings and explicit robot start/stop controls. Robot joints now use
  OS controllers and scaled motor/encoder streams. Added differential-drive
  command conversion and wheel-feedback odometry configured through URDF.
  Added automatic PID tuning, controller setpoint streams and servo command
  streams; servo angles now use radians. Added live scalar `stream echo`,
  periodic writes to multiple streams and incoming OSC bindings that map
  message arguments to scalar streams. Improved encoder-status freshness,
  control and robot command completion, and URDF validation errors. Restored
  OV5640 capture, improved RTSP streaming reliability and added runtime camera
  orientation controls. Added Mac pointer controls and shell completion.
  Fixed return to external display shells and repeated PCF8563 error logging.
  Enabled runtime GPIO/PWM on GOOUUU GPIO2/3/45/46 and explicitly enabled
  Sticky battery charging at boot.
- **4.17.5** — 2026-11-02 — Added a screen keyboard overlay with full,
  symbols, and compact T-Deck punctuation modes, touch and arrow-key navigation,
  and configurable key or edge-swipe activation. Keyboard overlays preserve
  terminal colors. Added edge-swipe touch gestures and Python/Lua board
  information APIs. Added `audio mute` to silence output while playback
  continues. Bare `display relax` now runs one second of recovery on the first
  supported display. Fixed startup crashes when Wi-Fi is disabled and
  background services use networking.
- **4.17.4** — 2026-10-31 — Added PID and hysteresis feedback controllers
  with timestamped measurements, exclusive output control, shell commands and
  Python/Lua APIs. Added the optional robot library for calibrated servo-position
  and motor/encoder-velocity joints on supported ESP32-S3 devices with executable
  PSRAM. Reduced peak memory use for Docs and Playground installation by
  streaming verified downloads to storage. Shared download verification now
  covers native modules and Zoo, with improved installation rollback and HTTP
  redirect handling. Improved PCM conversion, audio-buffer wakeups, input
  wakeups and app/job scheduling. Fixed concurrent service initialization,
  parameter-provider shutdown and display attachment races, and bounded memory
  compaction work during low-memory recovery. Fixed CL-32 RLCD detection on
  modules without register readback. Fixed repeated Writer recovery and
  metadata writes on FAT filesystems, preserving the previous snapshot if
  replacement fails.
- **4.17.3** — 2026-10-31 — Added SC2 setup and provider worker startup
  in Messages, with saving and deletion progress popups. SC2 relay fields now
  accept `host:port` addresses. Leaving a chat room hides it while retaining
  history for rejoining. Contacts now explains unavailable chat endpoints.
  Unified CL-32 RLCD and e-paper builds under `cl_32` with automatic display
  detection. CL-32, Sticky, and X4 Pro display selectors are board-only and
  hidden from manual expansion attachment. The full flavor now includes the
  concrete SSD1677 and SSD2677 expansion drivers.
- **4.17.2** — 2026-10-30 — Added SSD2677 support for Sticky V2 with
  automatic display-controller detection, Fastwave pulse refresh, native-app
  raster output and sleep/resume. Improved V2 refresh response and reduced
  ghosting with windowed transfers and revised settling. Both Sticky revisions
  now default to display scale 2, while retaining saved scale preferences.
- **4.17.1** — 2026-10-30 — Added Seeed reTerminal Sticky support with
  Fastwave e-paper refresh, touch, IMU gestures, PDM microphone capture and
  battery monitoring. Added runtime display rotation and integer scaling,
  with improved app redraw, touch direction and Sketch canvas preservation.
  Added LR11xx radio support and ThinkNode M9 radio bindings, fixed keypad
  backlight PWM, and added authenticated RTSP streaming. Improved shared
  memory reclamation, safe compaction, document layout memory use and
  out-of-memory reporting. Fixed presenter stack overflows, CPU starvation
  during document, audio and HTTP processing, and lost PSRAM updates on
  affected classic ESP32 chips.
- **4.17.0** — 2026-10-27 — Added Sealed Chat (SC2) with end-to-end
  encrypted direct messages and named private rooms, authenticated room
  invitations, signed public rooms, safety-number verification, readable
  sender labels, and shell completion. Added signed relay discovery, relay
  key pinning, fallback relays, and Python/Lua SC2 APIs. The `sc2-sync`
  worker follows explicit job start/stop controls. `chatd` can host a small
  SC2 relay alongside legacy v1. Added configurable low-voltage actions to
  `batmon` and CAN bus management in the I/O app. Fixed CL-32 sleep/wake
  behavior and power splash screens.
- **4.16.32** — 2026-10-26 — Added a tabbed messaging manager and direct Chat
  access from Contacts. Fixed MeshCore send stack usage. Added Pi0cket CL-32
  e-paper board support alongside RLCD, with held modifiers, session shortcuts,
  and keyboard wake from sleep. Added the reusable SSD1685 driver with Fastwave,
  native-app raster output, and pulse refresh by default. Extended `display relax`
  to all supported e-paper displays. Added named display profiles and improved
  runtime attachment with resolution and rotation lists. The function generator
  now fits smaller displays.
- **4.16.31** — 2026-10-25 — Chat now retains received and sent messages
  on disk with fast channel switching and access to older history. Added TWAI
  CAN expansion support and shell controls. Improved BLE keyboard compatibility,
  fixed large-display rendering, and preserved full color in browser mirroring.
- **4.16.30** — 2026-10-24 — Faster native-app discovery at boot and reduced
  alert-tone SRAM use. Added Jet background caching and Python/Lua access to
  terminal colors. Display snapshots now mirror unscaled full-screen RGB565
  frames as dithered monochrome images.
- **4.16.29** — 2026-10-24 — Added the optional `rfscan` graphical radio
  scanner with live RSSI graphs, fast band sweeps and waterfalls on color and
  monochrome displays. Added touchscreen tap, double-tap, hold and swipe
  gestures.
- **4.16.28** — 2026-10-23 — Added the optional Jet 3D renderer for Python
  and Lua, with textured meshes, lighting, sprites, particles, shaders and asset
  loading on color and dithered monochrome displays. Fixed streaming-script
  terminal redraw and native-app audio on T-Deck and other expansion outputs.
- **4.16.27** — 2026-10-22 — Added named motor and encoder services with
  shell controls and Python/Lua bindings. DRV8830 motors use normalized signed
  drive commands over named I2C buses, with an optional fault input. Native
  A/B encoders support explicit x1, x2, and x4 counting modes, signed counts,
  and reset. Fixed SSD1306/SH1106 OLED attachment on named buses and reduced
  I2C refresh overhead; OLED emotion faces now default to animated 25 fps
  submissions. Emotion colors follow terminal settings, with independent
  foreground/background overrides. Fixed T-Deck keyboard and Wi-Fi wake
  regressions, restored keyboard backlight state after suspend, and preserved
  SD power and SPI chip selects during light sleep.
- **4.16.25** — 2026-10-21 — Added an optional emotion engine for
  ESP32-S3 devices with executable PSRAM. Python and Lua scripts can animate
  21 Cozmo-style expressions on supported display targets, control gaze and
  blinking, and play four reaction sounds. Faces animate independently of
  script work and pause with foreground sessions. Added examples and API
  documentation, and fixed a reboot during face cleanup.
- **4.16.24** — 2026-10-21 — Added GNSS output controls for recognized
  receivers and software release of T-Deck's shared Grove UART. Shell tables
  and the I/O TUI now fit terminal width. KEY short and long presses support
  configurable actions, including suspend, sleep, and deep sleep. Fixed suspend
  wake for supported wired keyboards. App discovery runs before shells start;
  T-Deck's keyboard backlight starts disabled.
  Added reusable trackball pointer input and the `pointer-arrows` job, with
  held-key repeat and adjustable `min-vector` sensitivity (default `2`).
  Added RX gain controls for SX1262, RFM95, and RFM69 radios. Contacts now
  supports trust/block, rename, link/remove, filtering, and status, with
  discoverable help and visible edit cursors.
- **4.16.23** — 2026-10-20 — Improved T-Deck trackball navigation and
  keyboard shortcuts, including Mic for Tab and Shift+Mic for Ctrl.
  Added `setterm backlight` controls. Fixed held keys, typing repeat,
  native foreground input, T-Deck GNSS registration, and SX1262 wake from sleep.
- **4.16.22** — 2026-10-20 — Added optional lossless LZ4 compression for DLP
  display connections. Set `compressed=1` when attaching `spi-dlp` or
  `stream-dlp` displays; saved startup attachments and board manifests retain
  the setting. Senders negotiate support and choose raw, RLE, or LZ4 per block,
  with raw/RLE fallback for older endpoints. DLP display servers accept LZ4
  updates without a separate setting. Compression preserves pixel values and
  works across supported pixel formats over SPI and ordered byte streams.
  Fastwave e-paper updates now pace new images independently of settling
  cycles, allowing pending pixel transitions to continue between frames.
- **4.16.21** — 2026-10-19 — Added Fastwave waveforms for SolarWriter and
  supported CrowPanel e-paper panels, with automatic cleanup and recovery.
  The cancellable `display relax` command runs repeated black/white recovery
  cycles and restores the saved image and refresh settings afterward.
  SSD1683 displays now accept monochrome raster frames from native apps,
  including scaled and dithered emulator output. Writerdeck now includes the
  synthesizer and shared synth service for native-app audio.
- **4.16.20** — 2026-10-19 — Added native IRC to unified Chat with verified
  TLS, optional SASL authentication, channels, private messages, automatic
  reconnect and rejoin, bounded buffers, and flood control. Each IRC instance
  has independent server, nickname, authentication, and conversation settings.
  Gateway, MeshCore, and Link now support named instances with isolated
  messaging state. MeshCore supports independent radio and BLE companion
  instances; Link instances use named transports.
  Added common instance setup, connection, join, and private conversation
  controls across the shell, Chat, Python, and Lua. Removing an instance also
  deletes its local history, notifications, settings, and credentials, cancels
  queued sends, and finishes interrupted removal after reboot.
  Moved messaging profiles, shared credentials, radio profiles, and ESP-NOW
  peers to mounted storage, with checked migration from legacy NVS settings.
  Fixed display-shell stack overflows during IRC setup and disconnect, provider
  completion, join metadata, and direct-message security metadata. Chat uses
  shell quoting rules for setup commands, excludes credentials from input
  history, and displays connection and authentication failures. IRC status
  includes SASL rejection codes and server reasons.
  Fixed DLP exit shortcuts and display attachment stack usage. BLE discovery
  can run while the keyboard is reconnecting.
- **4.16.19** — 2026-10-18 — Serve named displays with `dlp` over USB/UART,
  TCP/Wi-Fi, BLE, or compatible radio byte streams. Attach remote displays with
  `stream-dlp`, or open private DLP connections from Python and Lua without
  registering a display. SPI attachment is now named `spi-dlp`.
  Windowed uploads, compact framing, and compressed changed-region updates
  improve transfer throughput. Display serving uses performance mode and
  reports presentation timings; receivers wait for reconnect and restore the
  shell on exit. Detaching releases display buffers and the stream claim.
  Added raw TCP and native BLE L2CAP CoC byte streams, with shell commands,
  completion, and Python/Lua BLE endpoint configuration. BLE streams coexist
  with the input keyboard and currently accept unpaired connections.
  Link stream protocol v3 adds windowed transfers and receiver credits for
  sustained traffic with backpressure and prompt interactive writes. MeshCore
  uses a smaller window with radio-specific timings. Both stream endpoints
  must be updated; Chat and outer Link packet framing are unchanged.
  Port shells remain responsive on idle or disconnected streams. Added a
  navigation guide covering shared controls and board-specific keys.
- **4.16.18** — 2026-10-17 — Added a resumable external Amiga 500 app for
  ESP32-S3 devices with PSRAM, with 1 MiB guest RAM, keyboard, mouse and touch
  input, joystick emulation, audio, and one read-only ADF floppy drive.
  Kickstart 1.3 ROM and disk images are supplied separately. The guest screen
  fits the display, and function keys select keyboard, mouse, or joystick mode.
  Amiga audio preserves pitch as emulation speed changes, with adaptive
  buffering and more regular video updates under load.
  Reduced native service-call overhead and accelerated indexed-color conversion
  for monochrome displays. Added optional frame-buffer exchange and cooperative
  CPU checkpoints for foreground modules, reducing frame copies and unnecessary
  sleeps in Amiga, Macintosh Plus, DOOM, Tiny386, and accelerated Apple II use.
  Foreground modules gain mouse and touch events and read-only calendar access;
  video restores the latest frame after session switching. Amiga ROM and disk
  paths support relative names and tab completion.
  Added the compact `classic` firmware profile as the default for classic ESP32
  targets, retaining Python, Playground, writing, media, communications, and
  board controls, including the ODROID-GO ADC D-pad.
  Fixed incremental linker generation after memory-layout configuration changes.
- **4.16.17** — 2026-10-17 — Added generic SPI display attachment through
  Display Link Protocol (DLP), with discovered dimensions and pixel formats,
  optional READY and RESET lines, changed-region uploads, and optional RLE
  compression. The portable protocol also supports ordered byte streams.
  Added a 6×8 bitmap terminal font for small displays.
  Recorder, Player, WebRadio, VPlay, and Invaders now adapt to small display
  targets, including 128×64 and 240×64. Sketch reports insufficient resolution
  and returns to the shell on displays smaller than 200×200.
  Added a German Epson HX-20 keyboard profile.
- **4.16.16** — 2026-10-16 — Added resumable external DOOM and
  Macintosh Plus apps for ESP32-S3 devices with PSRAM. DOOM supports
  DOOM/DOOM II IWADs, keyboard controls, sound effects, display fitting,
  and monochrome conversion; game data is supplied separately.
  Macintosh Plus provides 4 MiB guest RAM, keyboard-controlled mouse,
  one SCSI hard disk or raw floppy image, and persistent PRAM. A Plus v3
  ROM adapts the guest screen to the selected display; ROMs and disks
  are supplied separately.
  Fixed foreground video startup on smaller displays, including DOOM by 
  fitting source frames before validating output dimensions.
  Rotated TFT frames now use managed PSRAM, fixing presentation failures
  when the SDK heap cannot supply rotation buffers.
  Standalone ESP-DL library builds now prepare their own ESP32-S3 SDK
  without requiring an existing firmware build.
- **4.16.15** — 2026-10-14 — Added Files-style Space selection to both
  FTP and SFTP panes. Copy, move, and delete operate on marked files and
  directories; completed items are unmarked, and a failure stops the batch.
  Delete now removes the character under the shell command-line cursor.
  Prompt paths longer than half the terminal width show only the last directory,
  without changing the working directory.
  Writerdeck now includes speech, Player, and Recorder, and omits the inference
  and RTSP groups.
- **4.16.14** — 2026-10-14 — Added a reusable DS3231 I2C real-time clock
  expansion driver with named buses, optional active-low interrupt wiring,
  a 2000–2099 UTC calendar, and second-resolution Alarm 1 support through
  the existing time/RTC shell, Python, and Lua APIs. Reads accept 12-hour
  and 24-hour clocks; oscillator-stop status marks time unreliable until
  it is set. Countdown timers are unsupported.
  SolarWriter now automatically attaches board-owned `rtc0` at `0x68`
  on the shared fuel-gauge I2C bus (SDA GPIO8, SCL GPIO9). Its RTC driver
  is included in every flavor, including `writerdeck`; INT/SQW is unbound
  in the default profile.
- **4.16.13** — 2026-10-14 — Added managed PSRAM allocation that groups
  large buffers separately from resident executable images and metadata,
  merges adjacent free blocks, and reclaims unused native libraries under
  memory pressure. Active library consumers and suspended application sessions
  retain their state. `mem` reports managed PSRAM and its largest free block;
  `mem reclaim` releases unused libraries, and `mem policy` shows SDK heap
  availability separately.
  ESP-DL now releases activation workspace between inference calls, allowing
  image preprocessing to reuse that memory while weights remain loaded.
  Reduced Zoo startup and exit delays by eliminating repeated catalog parsing
  and improving allocation and cleanup of small objects.
  Fixed silent short alarm tones and kept tone sequences on one audio stream
  through pauses and playback completion.
  Fixed Help updates with more than 256 pages; firmware and manual generation
  now support up to 1024 pages. Packed resident Help metadata to reduce PSRAM
  fragmentation.
- **4.16.12** — 2026-10-14 — Added resident native libraries and the
  library module category on ESP32-S3 devices with PSRAM. Libraries load on
  demand, share APIs between consumers, and stay resident until explicitly
  unloaded; active consumers prevent unloading or removal.
  Added the downloadable ESP-DL inference engine through `pkg install espdl`,
  with single, auto, and dual-core execution through the existing model,
  Python, Lua, and native APIs. Models retain the engine until unloaded;
  `model backend` reports the selected provider. Model loading uses the
  installed library without downloading code automatically.
  Consolidated firmware profiles to standard `full` and compact `writerdeck`,
  retiring `vga32`, `rover`, `core`, and `netrunner`. Both profiles use the
  downloadable engine; custom flavors can still include ESP-DL in firmware.
  Writerdeck retains Python and Playground, plus `pkg` on supported targets,
  and fits the smaller CrowPanel OTA slots and classic-ESP32 factory slots.
  Added signed OTA flavor redirects for future renames, saving the resolved
  target only after a successful verified upgrade. Writerdeck keeps its
  published name for now; no redirect is enabled.
- **4.16.11** — 2026-10-13 — Added `shutdown` on all targets, with
  app, job, and radio cleanup and persistent storage flushing and unmounting.
  Uses hardware cutoff on CL32, Waveshare ESP32-S3-ePaper-3.97, and
  T-LoRa-Pager, turns off supported peripheral rails, and otherwise enters
  deep sleep. Shutdown allows only physical power/KEY wake and starts a
  fresh boot; RTC and scheduled timer wake are disabled.
  Added state splashes: **Suspended**, **Sleeping**, and **Powered off**,
  including a completed native refresh before e-paper power-down.
  Suspend and light-sleep wake redraw foreground and auxiliary displays.
  Fixed ESP-DL patch application in cached PlatformIO builds after managed
  dependency restoration.
- **4.16.10** — 2026-10-13 — Added RTSP client Basic and Digest MD5
  authentication with inline URL credentials or up to four saved accounts
  managed by `rtsp-auth`. Player titles and connection messages hide URL
  passwords. FTP, SFTP, and Telnet now complete hostname aliases from
  `.ssh/hosts`, including SFTP `user@` prefixes and Telnet raw mode.
  FTP and SFTP gain `PgUp`/`PgDn` paging, Backspace parent navigation,
  and `h` to toggle hidden files and directories in both panes.
  The default BLE device name now uses the configured hostname and is
  restored when a BLE peripheral app closes.
- **4.16.9** — 2026-10-13 — Added the SolarWriter board profile for the
  Elecrow 5.79-inch CrowPanel with microphone, shared DAC/amplifier output,
  and battery gauge. Added reusable INMP441 expansion audio with 16 kHz mono
  capture and optional shared-clock stereo playback, and the LC709203F fuel
  gauge with CRC-checked voltage/state of charge and configurable battery
  capacity. Corrected shared I2S playback clock ownership.
  Added monochrome `refresh=pulse` for Elecrow 5.79-inch dual-SSD1683,
  Waveshare 4.2-inch V2/rev2.2, and Elecrow 4.2-inch green-sticker panels.
  Pulse mode provides per-pixel drive budgets, asynchronous updates while
  pixels settle, manual waveform/SPI/power tuning, and fixed or adaptive
  native cleanup. Failed pulse scans recover through native refresh.
  The green-sticker board starts in pulse mode with its calibrated preset
  and fixed cleanup every eight changed targets. Corrected its active-low
  BUSY handling and preserved CrowPanel display control pins during automatic
  light sleep.
- **4.16.8** — 2026-10-12 — Apple II Plus now bundles its system and Disk II
  ROMs. `apple2` starts BASIC without external assets; `apple2 file.nib`
  boots a disk, and Files opens NIB images with the installed module.
  Added the resumable Tiny386 module with embedded SeaBIOS, bootable PC
  floppy and IDE hard-disk images, with direct storage access and synced writes.
  Raw FAT `.img` files can be mounted for host file edits, and `disk create`
  makes new MBR/FAT images. Native apps can query foreground
  display dimensions; Tiny386 text follows the selected display resolution.
  Simplified the manual around usage and added an architecture overview.
- **4.16.7** — 2026-10-11 — Added resumable external foreground apps on
  ESP32-S3 devices with PSRAM. Installed apps appear in the app registry and
  launch by name, through `session create`, or directly with `load`.
  Apps declare their worker and memory requirements before launch; switching
  sessions retains their state while releasing display and audio ownership.
  Added the Apple II Plus module with text and graphics, two NIB disk drives,
  keyboard, paddles, speaker, and explicit disk saves. Game Boy is now an
  external app with cartridge saves, held-button input, four-shade video, and
  optional stereo audio. Files opens `.gb` ROMs through the installed module.
  ROM and disk images are supplied separately. The module catalog contains
  apps, jobs, and drivers; both emulators use the common foreground app
  lifecycle. Foreground modules gain asynchronous indexed video, joined audio
  callbacks, and input release/reset events. Corrected PWM dependencies for
  display backlight drivers in focused builds.
- **4.16.6** — 2026-10-11 — Added calibrated positional servo control
  through the `servo` command and `solaros.servo` in Python and Lua, with
  explicit angle/pulse limits, optional inversion, and named outputs.
  Opening reserves an output without pulses; disable retains the reservation,
  while close releases it. Scripts close their servos on interpreter exit.
  PWM gains provider discovery, `provider:number` output names, and pulse-width
  commands while retaining native GPIO shorthand. Added the reusable PCA9685
  I2C expansion driver with 16 PWM channels, usable for general PWM or servos.
  Outputs enforce their controller's shared-frequency constraints; all PCA9685
  channels share one frequency. Servo support and the PCA9685 driver are
  included in the full flavor where supported.
- **4.16.5** — 2026-10-10 — Added Elecrow ThinkNode M9 support with a
  320x240 ST7789 display, backlit STC8H QWERTY keypad, microSD, PCF8563 RTC,
  NMEA GNSS, battery ADC, PWM buzzer, USB/UART console, Wi-Fi, and BLE.
  The keypad provides app-exit and function keys plus a compose layer for
  missing shell characters, tab completion, and scrollback navigation.
  Its I2C address identifies board revisions; revision 1.1 requires
  `active = 1` for GNSS power in the manifest. GNSS starts powered off;
  use `gnss power on` to enable it. Added reusable STC8H keyboard and
  NMEA 0183 GNSS expansion drivers, with background RMC/GGA reception and
  optional alternate-baud detection. Named I2C buses now use independent
  controllers while retaining the board's primary bus for legacy drivers.
  TFT displays support board-declared active-low power rails. ODROID-GO
  gains runtime I2C buses on free GPIO4/GPIO15 through `expansion bus create`.
- **4.16.4** — 2026-10-08 — Python and Lua BLE HID APIs gain saved-host
  listing, explicit host selection, disconnect, and per-host pairing removal.
  Manual mode offers reconnects only to the selected host and can pair a
  new host while retaining existing pairings and the local input keyboard.
  Connected host names are read asynchronously when available. Reconnects
  use the saved bond's security settings, and the HID GATT database stays
  stable across BLE restarts. Explicit pairing can replace an unused bond
  when storage is full while preserving the remembered input keyboard and
  connected peers.
- **4.16.3** — 2026-10-08 — Added the reusable M5Stack Tab5 Keyboard
  expansion driver with named I2C bindings, an optional interrupt, physical
  press/release events, key repeat, held modifiers, and the printed Sym layer.
  Runtime keymaps can be inspected, loaded, and reset through `input keymap`.
  The full flavor includes the driver on ESP32 and ESP32-S3 boards with
  expansion I2C support. The Waveshare 4G/e-paper profile now uses Tab5 as
  fixed `keyboard0` at `0x6d`, with INT on GPIO41, replacing its Inputronic
  default and freeing GPIO40 for expansion.
- **4.16.2** — 2026-10-06 — Added the reusable Soldered Inputronic
  keyboard driver and enabled it on the custom Waveshare 4G/e-paper profile.
  TCA8418 keyboards share one controller backend with separate generic,
  Inputronic, and LilyGO Pager mapping profiles. The generic driver supports
  configurable matrix geometry. All three support validated JSON keymaps,
  inspection and reset through `input keymap`, and map loading and reset from
  Python and Lua. Source mapping is owned by the reusable input-keymap
  service, with source-local physical IDs, optional matrix selectors, and
  capability discovery through the shell and both runtimes. Keyboard profiles
  have shared descriptions for a desktop Python keymap CLI and
  validated build-time custom defaults, selected per keyboard profile.
  Runtime map loading and reset retain those compiled defaults. The Pager
  profile retains its symbol layer and backlight;
  custom Pager configurations should use `lilygo-pager-keyboard` in place of
  `tca8418`. Python and Lua can exclusively capture a named local keyboard
  with source-specific key presses, releases, HID usages, and modifiers for
  forwarding utilities. Capture bypasses local shortcuts and releases on
  runtime teardown; queue loss and source removal signal an input reset.
- **4.16.1** — 2026-10-06 — Camera expansion attachments can use a
  named I2C bus for SCCB control, including the board-owned bus wired to the
  CL32 camera connector, or explicit SIOD/SIOC pins. Shared bus devices remain
  available when the camera stops; the camera retains its bus lease until
  detach. Corrected C++ exception configuration for ESP-DL builds, including
  existing SDK configuration files.
- **4.16.0** — 2026-10-05 — Added reusable computer vision and resident
  ESP-DL inference for Python, Lua, shell commands, and native modules.
  Scripts can decode QR codes and use image statistics, histograms,
  thresholding, filters, morphology, image differences, and blob detection.
  On ESP32-S3 with PSRAM, `model` loads shared resident models and checked
  bundles with native image preparation, classification, and PICO detection;
  single, automatic, and dual-core execution modes are available. OS-owned
  `pipeline` jobs process pictures, camera streams, or JPEG RTSP feeds and
  expose bounded latest results after the configuring script exits. The
  `zoo` browser searches the hosted catalog and installs hash-verified model
  bundles on SD or flash through staged replacement. Models remain resident
  until explicitly unloaded or rebooted; local cameras retain exclusive
  ownership. The full flavor enables these services where supported.
- **4.15.19** — 2026-10-04 — Added Xteink X4 Pro support with an
  800x480 e-paper display, GT911 touch and Home pad, fixed-mix warm/cool
  frontlight brightness, one-bit SDMMC storage, BM8563-compatible RTC,
  CW2017 battery gauge, navigation buttons, USB/UART consoles, Wi-Fi, and BLE.
  One image identifies SSD1677, UC8179, or UC8279 displays on first use and
  caches the controller only after successful initialization. Added reusable
  UC8179 and UC8279 e-paper, PCF8563/BM8563 RTC, and CW2017 fuel-gauge
  expansion drivers, plus optional GT911 reset, power, and Home-key bindings
  and SDMMC rail power cycling.
- **4.15.18** — 2026-10-02 — Reduced firmware-resident documentation to
  a searchable topic directory and a small setup and recovery guide. Full
  guides and scripting API references remain in the signed downloadable
  manual and on the website. Run `help update` on devices with Wi-Fi, PSRAM,
  and SD storage to install the exact-version manual; it remains readable
  offline while its storage is mounted. The agent uses downloaded Quick
  references or setup instructions when the manual is unavailable.
- **4.15.17** — 2026-10-02 — Python and Lua gain
  `solaros.storage.write_file()` for creating, saving, and appending text or
  binary files through the storage service. Writes support up to 64 KiB per
  call and flush and sync the file before returning the byte count.
- **4.15.16** — 2026-10-02 — MeshCore group conversations identify radio
  and companion transports; unavailable channels remain readable as history
  and reject new sends. Chat follows actual delivery updates, and messages
  interrupted by a restart are restored as failed instead of queued. Contacts
  now retain up to 512 contacts and 576 endpoints, with migration of existing
  contact IDs and trust settings. Companion imports preserve retained contacts,
  batch their storage writes, and report imported, skipped, and supported
  contact counts. An online MeshCore BLE companion displays the radio icon.
- **4.15.15** — 2026-10-01 — Updated to ESP-IDF 5.5.5 and pinned the
  pioarduino platform to release `55.03.312-1` for reproducible builds.
  PlatformIO Core 6.2.0 or newer is required. The NimBLE overlay retains
  transactional dynamic GATT registration and guards an absent connection
  awareness table when GATT caching is enabled.
- **4.15.14** — 2026-10-01 — `player` and `vplay` gain
  backward/forward seeking in ten-second steps with `<`/`>` and shared
  rewind/forward buttons. Seeking retains the selected track and pause
  state, releases queued audio, and rebases playback timing. Player supports
  seeking in both graphical and text interfaces. WAV seeks to sample
  boundaries; MP3 scans frame headers and decodes a bounded reservoir/filter
  warm-up near the target. MPEG uses timestamped intra-frame seeking with
  video-reference and MP2 warm-up, falling back to sequential decoding when
  timestamps are unavailable. Seek processing remains bounded, cancellable,
  and watchdog-safe, preserves audio/video timing, and displays SEEKING while
  preparing playback. Player, WebRadio, and VPlay share a compact bottom
  controls panel with status/time above volume and a larger media viewport.
  WebRadio adds elapsed output time, clickable transport controls, and Space
  pause/resume. The middle Stop/Play control indicates pause while paused;
  seek icons match the other controls' height.
- **4.15.13** — 2026-10-01 — Files opens MPEG-1 `.mpg` and
  `.mpeg` files in `vplay` when the app is installed, including uppercase
  extensions. Closing playback returns to the file browser. The Files help
  lists the MPEG association alongside its other supported file types.
- **4.15.12** — 2026-10-01 — RTSP now uses the common player
  header, volume bar, and clickable Stop/Play control. Enter or Space stops
  playback without closing the app; Play reconnects to the same source after
  its workers release their resources. The audio-only oscilloscope fills the
  available viewport and expands edge-to-edge in full screen, where controls
  are hidden. `vplay` adds tab completion for size options and file paths.
- **4.15.11** — 2026-10-01 — Added `vplay` for MPEG-1 program
  stream files with optional MP2 audio. Playback uses bounded PSRAM buffers,
  audio-clock synchronization, native RGB565 or monochrome output, and
  ESP32-S3 SIMD color conversion. The shared player controls provide pause,
  Stop/Play, volume, and previous/next MPEG files in the current folder.
  Fit, actual-size, and full-screen modes are available; the source limit
  is 640x480. MPEG-2, H.264, AVI, and transport streams are not supported.
- **4.15.10** — 2026-10-01 — Shared JPEG decoding now uses a
  fast ROM path and bounded ESP32-S3 SIMD acceleration, with fallbacks for
  unsupported images or limited working memory. Color and monochrome consumers
  share the improved decoder, and fit-mode output avoids full-size intermediate
  rasters. Reduced idle SRAM usage by moving suitable registry state to PSRAM
  and allocating display-layout, Telnet, Chat, DAQ, and Synth working buffers
  only when needed.
- **4.15.9** — 2026-10-01 — Python and Lua gain owned camera
  snapshots, local stream frames, native frame-to-image presentation, and
  asynchronous RTSP receiver handles. JPEG save failures report the path and
  filesystem cause. Native RTSP playback retries transient failures with
  bounded backoff, discards frames from previous connections, and recovers
  audio after forward clock jumps. The viewer accepts addresses without
  `rtsp://`; omitted control ports default to TCP 554.
- **4.15.8** — 2026-10-01 — DVP cameras are reusable expansion
  devices and exclusive typed video sources in `streams`. The native `rtsp`
  app plays JPEG/L16 streams with bounded video/audio buffering, global
  volume, an audio-only oscilloscope, full-screen viewing, and frame
  diagnostics. Color TFTs with native RGB565 support bypass palette conversion;
  monochrome displays retain grayscale rendering. `rtspd` selects compatible
  audio/video stream IDs explicitly and offers source-aware tab completion.
- **4.15.7** — 2026-09-30 — Added the `rtspd` job for single-client
  RTSP publishing with RTP/JPEG video, RTP/L16 PCM audio, and RTCP timing.
  Explicit `video=` and `audio=` sources support camera-only, audio-only,
  or combined streams using standard UDP transport. Publishing follows source
  availability; `fps=0` removes the video rate cap. Runtime buffers are
  allocated only while the job runs, and stale data is discarded on reconnect.
- **4.15.6** — 2026-09-30 — Web now plays HTTP MJPEG camera feeds
  alongside its existing static image formats. Multipart stream detection
  accepts split headers and common server variations, while bounded frame
  buffering and cancellation keep live viewing responsive.
- **4.15.5** — 2026-09-30 — Added the GOOUUU ESP32-S3CAM board,
  OV2640 JPEG snapshots, and the `camera` command. Exclusive camera leases
  coordinate capture and streaming, with direct framebuffer DMA to PSRAM.
  The `cam-webd` job serves JPEG snapshots and a single-client MJPEG feed
  through asynchronous HTTP routes. Trusted-LAN viewing is unauthenticated
  by default; `auth=required` enables an optional bearer access code.
- **4.15.4** — 2026-09-29 — Updated CL-32 support for its current core
  firmware battery register and serialized ST7305 display transactions. ADC
  battery monitoring now uses a smoothed voltage trend with hysteresis to avoid
  erratic charger detection. Files, FTP, and SFTP add `Alt+S` and `AltGr+S`
  entry search; FTP and SFTP preserve the selected directory when returning to
  a parent. Tree views in Docs, Flash, and Playground now collapse the current
  branch with Left even when a leaf is selected.
- **4.15.3** — 2026-09-29 — Added the built-in `meshcore-ble` job for an
  external MeshCore companion. It pairs over BLE, synchronizes contacts,
  channels, and queued messages, and carries direct and group Chat traffic
  through the existing Contacts, Messages, and Inbox services while leaving
  the companion's identity and configuration authoritative. The BLE host can
  keep a keyboard and companion connected together, and native jobs now have
  an owned multi-peer GATT client ABI with passkey pairing. The gesture binding
  job is now named `gestures`. To remain within their flash limits, Rover and
  VGA32 no longer include Bluetooth, and Writerdeck no longer includes offline
  speech.
- **4.15.2** — 2026-09-29 — Added the standalone display-shell `deepsleep`
  command. It stops the ESP32 radios, powers down the primary display, and
  enters deep sleep with KEY, compatible RTC interrupt, scheduled timer, and
  RESET wake paths. Wake starts a fresh boot rather than restoring RAM state;
  this is ESP32 deep sleep, not hardware power-off.
- **4.15.1** — 2026-09-29 — Suspended devices now resume their configured
  power profile and display when a remembered BLE keyboard reconnects or sends
  a new key press. Release-only keyboard reports do not wake the device.
- **4.15.0** — 2026-09-28 — Added signed native ELF module packages for
  ESP32-S3 targets with PSRAM. The `pkg` package manager browses the versioned
  repository, verifies catalog signatures and host compatibility, and
  atomically installs verified application, job, and driver artifacts.
  Application modules become shell commands, while resident jobs and expansion
  drivers register with the normal SolarOS runtime and reactivate during boot.
  The repository includes source projects for acceptance modules across all
  three lifecycle paths, and CID can publish their signed catalogs
  independently of firmware OTA releases.
- **4.14.1** — 2026-09-26 — Added runtime display layouts: two to four
  physical displays can be joined into one logical canvas, while one physical
  display can be split into two independent logical viewports with their own
  sessions and frame exports. The built-in shell follows layout changes, and
  `Ctrl+Alt+Arrow` or `Ctrl+AltGr+Arrow` moves local input focus between split
  screens without interrupting either foreground application. Terminal geometry
  now uses the full display width at every text size, including unusually wide
  panels.
- **4.14.0** — 2026-09-26 — Added the Elecrow CrowPanel ESP32-S3 5.79-inch
  e-paper target with its 792x272 dual-SSD1683 display, non-flashing partial
  refresh, microSD, rotary controls, status LED, and expansion interfaces. The
  writerdeck flavor now focuses on file transfer, editing and reading, Python
  and Playground, image viewing, audio, and offline speech while omitting
  hardware-hacking and external-radio packages to fit the 8 MB OTA layout.
- **4.13.10** — 2026-09-26 — Added `ltop`, a resumable live task monitor for
  display and port terminals. It shows interval-based CPU load for each core,
  aggregate CPU load, internal and external memory utilization, and a
  width-aware task table with current CPU use, state, priority, and peak stack
  consumption.
- **4.13.9** — 2026-09-25 — Added the QDtech ES3N28P 2.8-inch target with
  its 320x240 ILI9341 display, SDMMC storage, ES8311 audio, battery monitor,
  status pixel, and expansion connectors. Python and Lua applications can now
  open static PNG, JPEG, GIF, and WebP images as native PSRAM-backed handles
  and draw them with clipping and nearest-neighbor scaling. View, Web, and
  Reader now share the native raster blitter for direct color and monochrome
  output. Full HTTP stream queues now backpressure the native worker until the
  consumer drains or cancels them instead of terminating the stream.
- **4.13.8** — 2026-09-25 — Running `ble` without arguments now opens a
  multi-tab BLE Inspector for scanning and connecting devices, browsing GATT
  services and characteristics, reading values, and writing hexadecimal data.
  The inspector exposes BLE keyboard and GATT operation settings, keeps key
  mnemonics visible, reports scan and connection progress and failures through
  standard TUI popups, and releases its connection when closed. Existing text
  subcommands remain available.
- **4.13.7** — 2026-09-25 — Improved offline PicoTTS playback with deeper
  buffering and smooth underrun recovery. Agent now preserves raw `ask` prompts,
  requests tool calls sequentially from Chat Completions-compatible providers,
  and isolates Python and Lua script runner state from foreground applications.
  BLE keyboard replacement now removes the previous keyboard bond and recovers
  conflicting stale bonds, so switching keyboards and pairing again after
  `ble forget` work reliably.
- **4.13.6** — 2026-09-22 — Added offline PicoTTS speech with runtime-loaded
  voice directories, an asynchronous native/Python/Lua service, and the `say`
  command for text or streaming plain-text files with progress, cancellation,
  pitch, and speed controls. `agent --tts` can speak final model answers while
  keeping tool activity and intermediate messages silent. PicoTTS voice assets
  are included in the repository for copying to device storage but remain
  outside the firmware image. Python and Lua apps can now discover native and
  installed Playground apps, hand off to another app, and open supported files
  or URLs. Their storage APIs add metadata, existence checks, bounded directory
  enumeration, and recursive directory creation. MicroPython integers now
  support the signed 64-bit range.
- **4.13.5** — 2026-09-22 — FTP now starts as a disconnected file manager and
  opens connection setup with `F2`/`n`; its Copy, Move, Mkdir, and Delete
  function keys and letter mnemonics now match Files. Added a two-pane `sftp` file
  manager with the same browsing, recursive copy/move/delete, mkdir, viewing,
  progress, and cursor-retention behavior over the existing SSH transport and
  SFTP subsystem. SFTP supports known hosts, host aliases, password or key
  authentication, an `F2` connection form, and the compatible direct-connect
  command-line form, including `user@host:path`. Connection forms keep a visible
  cursor in the active field. FTP and SFTP reopen on the password field when
  authentication fails instead of exposing a low-level error. FTP reports
  refused, timed-out, and unreachable connections without a generic ESP error.
- **4.13.4** — 2026-09-21 — Added a full-screen, overlay-free Palm Graffiti
  keyboard job with alphanumeric templates, Palm editing gestures, and
  automatic letter/number selection from the stroke's starting region. It
  accepts absolute touch devices attached at runtime without taking the
  foreground application's pointer stream. Added the MGC3130/Skywriter
  expansion driver with 3D position, absolute hover-pointer, and gesture input.
  Gesture-capable devices now use a common source class and can bind advertised
  gestures and directions to shell commands or scripts through the
  `gesture-listener` job. `input emit` supports modifier chords such as
  `ALT+RIGHT`, releases synthetic modifiers correctly, and gesture binding
  completion now suggests live sources and their supported gestures. Idle
  listeners release their worker stack while preserving bindings.
- **4.13.3** — 2026-09-21 — Added `sftpsync`, a one-way incremental file and
  directory updater over a standard SSH server's SFTP subsystem. It supports
  recursive and dry-run modes, password and key authentication, Python and Lua
  bindings, per-file progress bars, and cancellation with `Ctrl+C`; matching
  size/modification-time pairs are skipped and destination-only files are
  preserved. SIM7670 GNSS startup now waits for the receiver to become ready,
  configures its positioning mode, and polls for a valid fix for the requested
  timeout instead of immediately returning the first invalid result. MAX17048
  battery readings now fetch voltage and state of charge in separate hardware
  transactions, fixing devices that otherwise reported a constant 100% charge.
- **4.13.2** — 2026-09-20 — Shell startup now defaults to `auto`: targets
  with board-owned SD storage use `/sdcard/.shell/startup` when the card mounts
  and fall back to flash when SD is unavailable. `setterm startup flash` and
  `setterm startup sd` remain explicit, no-fallback selections, while
  `setterm startup` reports the configured selection and currently resolved
  path.
- **4.13.1** — 2026-09-20 — Expansion driver attachment now offers guided
  selectors built from the live I/O map. Runtime display drivers register
  correctly on headless boards, including displays promoted from expansion
  manifests. The included expansion-export reference manifest combines a
  fixed CardKB keyboard and SSD1683 display. Compatible buses and pins show
  their routes and connector positions while excluding claimed resources.
  The unfinished form is preserved when opening the I/O pin map and bus
  manager, and manual resource entry remains available.
  Runtime device details can save their normalized attach command to the
  selected shell startup script, using the same idempotent startup workflow as
  runtime buses in I/O. Runtime buses and catalog-backed device attachments can
  now be exported as an atomic, versioned expansion manifest. The desktop board
  configurator imports that snapshot, validates it against the recorded base
  board, and promotes the tested hardware into an inherited board-owned target.
  Declarative board manifests now also preserve runtime MIDI buses during
  promotion.
- **4.13.0** — 2026-09-20 — Added the Waveshare
  ESP32-S3-SIM7670G-4G V2.0 target with SIM7670G LTE and GNSS, MAX17048
  battery monitoring, SDMMC storage, a WS2812B status pixel, software modem
  power/reset control, and the camera-off expansion pin surface. Cellular
  access now uses modem-independent saved profiles, a status/settings TUI,
  configurable serial rates, and a reusable PPP service rather than exposing
  modem-specific AT setup to normal users. The network service now presents a
  two-tab interface and routing model with persistent uplink priorities,
  Wi-Fi AP client routing, transport child TUIs, and WireGuard over whichever
  base path is selected. The new `pppd` job runs PPP over physical or virtual
  byte-stream ports as an uplink, downstream gateway, or routed peer; active
  PPP and SLIP links appear in network status. Ping can be stopped with Esc or
  Ctrl+C. Runtime metadata and the PPP monitor prefer PSRAM with safe internal
  fallback, the Network TUI no longer exhausts small foreground stacks, and
  runtime SSD1683 displays register correctly on headless boards.
- **4.12.2** — 2026-09-18 — Added an optional persistent BLE keyboard
  keepalive that periodically sends HID Exit Suspend, with a readable HID
  Information fallback and visible local attempt status. Keyboard Battery
  Service support now reads the initial level, follows notifications, and
  includes the latest percentage in shell, Python, and Lua BLE status output.
  Keepalive remains disabled by default because keyboard power policy is
  device-specific.
- **4.12.1** — 2026-09-18 — Edit now asks whether to save or discard pending
  changes before quitting. Files retains its function-key map while adding
  View, Edit, Copy, Move, Mkdir, Delete, and Zip letter shortcuts, with their
  mnemonic characters emphasized in the help bar.
- **4.12.0** — 2026-09-17 — Added the LilyGO T-Deck Plus target with its
  320x240 ST7789 display, GT911 touch controller, raw-matrix keyboard,
  five-way trackball, microSD slot, I2S speaker output, ES7210 microphone
  input, SX1262 radio, MIA-M10Q GNSS receiver, battery monitor, native USB
  CDC, Wi-Fi, and BLE. The new display, touch, keyboard, audio, and microphone
  paths use reusable expansion drivers and resource-managed bindings. GT911
  attachments can declare and probe both common strap addresses while claiming
  both addresses before startup. T-LoRa-Pager now sequences shared-SPI startup
  safely, keeps GNSS and NFC registry state in internal memory, uploads
  BHI260AP firmware without truncating 256-byte I2C transfers, and waits for
  the MIA-M10Q to become responsive during startup.
- **4.11.2** — 2026-09-17 — Added a native composite BLE HID peripheral API
  for Python and Lua applications. SolarOS devices can now advertise as a
  bonded and encrypted keyboard, mouse, and gamepad, send typed input reports,
  receive keyboard LED state, and clean up connections automatically when an
  application exits. Configured peripheral names now remain consistent after
  a host resolves the GATT device name. HID pairing passkeys are delivered to
  applications without interrupting remembered keyboard reconnects, and stale
  host bonds can be replaced without forgetting the physical keyboard. Python
  startup failures caused by fragmented internal memory now report the
  available and largest blocks and expose task-stack admission diagnostics
  through `mem policy`. Hardware commands now complete their GNSS, NFC, IMU,
  haptic, and charger subcommands and report explicitly when no matching
  hardware provider is registered.
- **4.11.1** — 2026-09-15 — Added T-LoRa-Pager support for the u-blox
  MIA-M10Q GNSS receiver, ST25R3916 NFC-A reader, BHI260AP six-axis IMU,
  XL9555 GPIO expander, DRV2605 haptic controller, and BQ25896 battery
  charger. GNSS, NFC, IMU, haptic, charger, temperature, and humidity access
  now use driver-agnostic services with matching shell and Python/Lua APIs.
  Pager power rails are modeled as XL9555 GPIO lines: GNSS and NFC remain off
  until requested, while SD power and its pull-up are enabled for reliable
  mounting. Hardware-provider registry state now uses PSRAM where available,
  preserving internal memory on targets that do not use these peripherals.
  The Python and Lua manuals were split into focused topic pages for easier
  navigation and agent lookup.
- **4.11.0** — 2026-09-12 — Replaced the Bluedroid BLE backend with
  NimBLE, reducing internal RAM use while retaining BLE keyboard pairing,
  reconnect, and sleep/wake support. Python and Lua applications can now
  connect to multiple BLE GATT peers, discover services and characteristics,
  read and write binary values, write without response, and receive
  notifications and indications. MTU negotiation supports transfers larger
  than 20 bytes. Applications can also define GATT services and
  characteristics, advertise a peripheral, and send notifications or confirmed
  indications through `solaros.ble.server`. Connections and server resources
  are application-owned and cleaned up on exit, with connection capacity
  reserved for the keyboard. Separate status-bar icons show Bluetooth
  enabled/disabled/scanning state and keyboard availability. Launcher
  scroll-only navigation now follows column-major order, and TCA8418 keyboards
  support `Sym+Enter` for Escape.
- **4.10.23** — 2026-09-11 — Added the configurable native graphical
  launcher. Launcher configurations now use readable Open Iconic names while
  retaining legacy numeric IDs, and Python/Lua graphics scripts can draw the
  same named icons at supported sizes.
- **4.10.22** — 2026-09-08 — The Wi-Fi TUI now presents a scanning popup,
  selectable networks, visible password entry, and management views for
  forgetting saved stations and adding, editing, or removing saved access
  points. Startup reconnects only to the most recently used saved station,
  avoiding a blocking scan across every remembered network. `expansion` now
  opens a device manager for browsing attached devices and categorized drivers,
  inspecting details, and attaching or detaching devices while `io` retains bus
  ownership. Shared TUIs automatically reclaim status and help rows on short
  displays and support transient full-screen toggling with `Alt+Enter`,
  AltGr+Enter, or CL-32 `File+OK`. OTA progress output is constrained to the
  terminal width so unit suffixes no longer wrap and redraw the progress bar on
  another row.
- **4.10.18** — 2026-09-04 — `help update` now reads catalog keyword metadata
  in its published string form and accepts signed manuals that omit
  package-gated topics from the active runtime index, fixing verification
  failures on boards without the ADC D-pad service. Valid downloaded manuals
  now remain available after an OS upgrade and are clearly marked as possibly
  outdated until refreshed or reset.
- **4.10.17** — 2026-09-04 — Shell path completion now understands quoted and
  backslash-escaped input and quotes completed filenames that contain spaces.
- **4.10.16** — 2026-09-04 — `ble forget` now clears the remembered
  keyboard's cached GATT service database as well as its bond, forcing service
  rediscovery when keyboard firmware changes move attribute handles.
- **4.10.15** — 2026-09-04 — Added the CL-32 target with its 384x168 ST7305
  reflective display, ATmega808-backed keyboard and battery monitor, PWM
  buzzer audio, SDSPI storage, PCF85063 RTC, native USB CDC, and expansion
  buses. Extended the ST7305 driver for the smaller panel geometry and board
  rotation. Diagnostic tones now follow the selected default playback device,
  including runtime-attached outputs. Edit gained `F2` Save, `F3` Find, and
  `F10` Quit aliases while retaining its portable Ctrl and Esc controls. The
  Waveshare ESP32-S3-RLCD-4.2 target is now named SolarTerm, with the
  `solar_term` board and PlatformIO environment identifiers. Inactive optional
  expansion-driver registries and the Telnet listener stack now use PSRAM,
  restoring internal RAM without moving scheduler, session, transport, or
  active hardware state out of internal memory.
- **4.10.14** — 2026-09-03 — Added optional one-hop SolarOS Link repeating to
  the packet-radio `radio-link` job. A headless device with one compatible
  radio can retransmit text, binary, acknowledgement, broadcast, and virtual
  stream frames while preserving the original Link identities. Relayed-frame
  marking, randomized forwarding delay, duplicate suppression, and a bounded
  queue prevent forwarding loops and reduce collisions. Job status reports
  forwarded, suppressed, queued, dropped, and invalid-frame counters.
- **4.10.13** — 2026-09-03 — Added an IPv4 layer-2 Wi-Fi repeater. The
  `wifi repeater` command and matching Python/Lua APIs bridge DHCP and IPv4/ARP
  traffic between an upstream station and downstream SoftAP without NAT, so
  downstream clients remain on the upstream subnet. Status includes learned
  clients and forwarding counters. The SoftAP automatically repeats the active
  saved profile's SSID and password; stopping retains the upstream link.
- **4.10.12** — 2026-09-02 — Added generic RTC alarm and timer support,
  including PCF85063 hardware alarms, plus a portable persistent scheduler with
  shell and Python/Lua APIs. Added NVS inventory and selective erase commands.
  Hardened downloadable help with signed metadata, verified cached pages, a
  compact catalog, larger page limits, runtime package gating, and corrected
  focused command pages and aliases.
- **4.10.11** — 2026-09-02 — Standardized the built-in flavor set around the
  board-first Applications, Background jobs, and Drivers model. Added the
  dedicated VGA32 flavor and aligned default board mappings, package
  resolution, documentation, and flash partition layouts.
- **4.10.10** — 2026-09-01 — Kept Telnet sessions responsive with a scoped
  low-latency Wi-Fi lease that restores the normal power-saving policy after
  disconnect. Added the PCM1808 capture-only I2S expansion driver and matching
  recording and Python/Lua support. Added interactive flavor configuration and
  the SolarOS builder for selecting packages and producing board images.
- **4.10.9** — 2026-08-31 — Added trusted MeshCore virtual serial ports. Two
  SolarOS devices can create matching peer-bound streams that carry reliable
  SolarOS Link framing inside end-to-end encrypted MeshCore direct packets, so
  standard MeshCore repeaters can route interactive shell or serial-bridge
  traffic without understanding SolarOS. The new `meshcore stream` commands
  create, inspect, and remove normal byte-stream ports for use with `com`,
  shell sessions, and `bridge`.
- **4.10.8** — 2026-08-31 — Added an unencrypted, anonymous-by-default `ftpd`
  background job with an export-root boundary and optional username/password
  login. Added a resumable two-pane `ftp` application for recursive copy, move,
  delete, directory creation, and viewing between local storage and passive-mode
  FTP servers. Added the shared native FTP client service and matching
  `solaros.ftp` Python and Lua bindings. FTP copy and move operations show
  Files-style progress, and same-directory refreshes preserve both pane
  positions.
- **4.10.7** — 2026-08-31 — Unified foreground application ownership and exit
  handling across native applications, scripts, remote sessions, and port
  shells, making terminal and display handoff deterministic. Game Boy now
  composes a clean frame when its session resumes instead of exposing stale
  display content.
- **4.10.6** — 2026-08-30 — Added a shared raster-frame presenter for bounded
  animation: MONO1, INDEX2, and INDEX8 frame contracts now describe source and
  destination geometry, display targets publish their supported formats and
  preferred 25-30 Hz cadence, and pending frames use latest-wins replacement.
  Game Boy moved into the `games` group and now runs its emulator at the fixed
  native frequency in a dedicated worker while Peanut-GB's 30 Hz LCD frame
  skip keeps unused video work out of the emulation path. It submits compact
  160x144 INDEX2 frames; TFTs render those four colors directly, while RLCD,
  PAL, and VGA use the common ordered-dither MONO1 fallback. Per-target pixel
  budgets select a sustainable scaled raster before presentation. Game Boy
  audio has bounded local gain and reports output blocks and peak level with
  the timing statistics. The obsolete Retro and Rover Retro flavors were
  removed, and the focused `rover-gameboy` flavor omits Invaders to fit classic
  4 MB targets.
  A `streaming_display` capability keeps Game Boy off e-paper targets. Normal
  terminal rendering now redraws changed rows and UI bands only. TFT terminal,
  INDEX8 GUI, and INDEX2 game output share one queued two-line DMA pump and
  upload coalesced changed regions; repeated RLCD direct frames update only the
  centered raster window after the initial full synchronization.
- **4.10.5** — 2026-08-30 — Writer no longer draws inline-code boxes around
  raw Markdown source while editing the active block, improving text
  readability without changing formatted inline-code or fenced-code rendering.
- **4.10.4** — 2026-08-30 — Web gained a visible Back, Reload, and Forward
  toolbar, bidirectional history with restored reading positions, direct
  pointer or touch activation, and non-wrapping link selection. Links now use
  the same font size as surrounding text, and page text locally reflows across
  five Reader-style zoom levels without refetching images.
- **4.10.3** — 2026-08-30 — Added dynamic `ssh` and `scp` host completion from
  aliases in `/.ssh/hosts`, including preservation of an explicit `user@`
  prefix. Unique SCP host matches append the remote-path colon. Edit and
  Hexedit now save with `Ctrl+S`, while `Ctrl+Q` and Esc quit without saving.
  Edit, Less, Reader, Writer, and Web now share `Ctrl+F` Find and `F3` Find
  Next controls with case-insensitive, wrapping search; Less and Reader retain
  their `/`, `n`, and `N` aliases.
- **4.10.2** — 2026-08-30 — Added adaptive color graphics for ILI9341 and
  ST7796 targets. GUI apps negotiate a lazily allocated 8-bit indexed canvas
  when they enter graphics mode and release it when graphics mode ends. TFT
  presentation converts only changed tiles through a small DMA scanline and
  uses compact tile fingerprints instead of a second color framebuffer.
  Missing PSRAM falls back to the original monochrome renderer without
  preventing app launch; one-bit displays retain the existing framebuffer and
  ordered-dither path. Python and Lua graphics gained `rgb(red, green, blue)`.
  Sketch now uses a white, red, blue, and black palette, saves interoperable
  indexed-color PNG files, and imports PNG, JPEG, and GIF images in color.
  View and Web preserve decoded image colors on indexed-color displays while
  retaining their original grayscale buffers on one-bit displays. View now
  scales fit-mode JPEG output during color conversion, avoiding the full RGB
  allocation peak for large photographs. Semantic GUI colors now use the
  persistent `setterm foreground` and `background` colors on color displays;
  explicit image, canvas, and script RGB colors remain literal.
  Display-targeted absolute pointer coordinates now follow that display's
  `setterm orientation` setting.
- **4.10.1** — 2026-08-30 — Added Sketch, the first native pointer-driven GUI
  application. Its Paint-style layout provides Save/Open/Import commands, a
  aligned top menu and sidebar buttons on one equal-sized grid, with tools for
  pen, line, rectangle, ellipse, bucket fill, eraser,
  clear, and stroke weight, plus four-shade color and pattern selectors. Its
  canvas is converted to a single opaque XBM blit for responsive redraws, and
  absolute-pointer motion does not redraw until it changes the image. Line,
  rectangle, and ellipse drags show the exact patterned, weighted result before
  release. Sketch
  launches without a pointer
  capability gate, warns when no pointer is currently registered, and accepts
  pointers attached later at runtime. It saves interoperable grayscale PNG
  files transactionally and imports PNG, JPEG, and GIF images. App state,
  canvas, browser, and decode buffers are cold allocated and released on exit.
- **4.10.0** — 2026-08-29 — Added Synth hold mode, which toggles notes on key
  press for sustained chords without requiring keys to remain held. Improved
  the board configurator handoff by printing exact build and upload commands
  while preserving the selected `SOLAR_OS_BOARD` profile.
- **4.9.2** — 2026-08-29 — Unified board-integrated hardware with the expansion
  lifecycle. Battery ADC, PCF85063 RTC, SHTC3 sensing, FT6336 touch, ST7305,
  ILI9341, ST7796, SSD1683, CVBS PAL, VGA32, SDMMC, ES8311/ES7210,
  ES8311-duplex, and ESP32-DAC providers now use target-aware, package-gated
  expansion drivers; built-in devices register as immutable board attachments,
  while compatible hardware can use the same drivers at runtime. Added an
  MCU-first desktop board-configuration TUI and one inherited TOML manifest as
  the complete source for a custom board profile. Migrated every maintained
  built-in target to the declarative manifest system. Improved expansion
  discovery with compact aligned driver columns and separate device blocks
  with bold names. Fixed board-defined battery-monitor attachment, and corrected
  playback stream negotiation on output-only codecs, restoring ODROID-GO
  ESP32-DAC playback. `aplay` and `arecord` can now run from display, UART, USB
  CDC, Telnet, and other port shells. PlatformIO build locking now degrades to
  an explicit warning-only no-op on Windows, where POSIX `flock` is unavailable.
  Physical acceptance passed on SolarTerm (Waveshare ESP32-S3-RLCD-4.2), Freenove FNK0104S,
  Elecrow CrowPanel, ODROID-GO, and ESP32-S3 DevKitC-1; Freenove ESP32-WROVER
  v3.0 CVBS output and SDMMC storage also passed.
- **4.9.1** — 2026-08-27 — Added mirrored `solaros.input` Python and Lua
  bindings with `sources`, `read`, `clear`, and `status`. Foreground scripts can
  receive touch coordinates and actions, relative mouse deltas and buttons,
  and normalized joystick axes with source/target metadata. Each interpreter
  uses a bounded, cancellation-aware queue with overflow telemetry; keyboard
  characters remain available through `solaros.tui.getch()`.
- **4.8.16** — 2026-08-26 — Added the Freenove FNK0104S ESP32-S3 4.0-inch
  target with a landscape 480x320 ST7796 display, PWM backlight, FT6336
  capacitive touch, duplex ES8311 speaker/microphone audio, four-bit SDMMC,
  battery ADC, native USB CDC, BOOT/KEY input, and UART/I2C/GPIO expansion
  metadata. Corrected its panel color polarity. Added a typed input registry
  and `input` diagnostics for keyboards, touch, relative mice, analog
  joysticks, D-pads, and buttons. `input test` reports source capabilities,
  event counters, and the latest accepted event; `input calibrate` stores
  optional absolute-pointer coordinate mappings. Source names and calibration
  actions are available through shell completion. Added generic
  display-targeted absolute/relative pointer events and normalized axis events
  for native applications that opt in. Pointer and axis queues are allocated
  only while matching sources exist. Integrated input hardware now uses the
  expansion lifecycle: Freenove touch and the TTGO VGA32 PS/2 keyboard start as
  board attachments, while CardKB, GPIO keys, PS/2 keyboards, standard
  three-button PS/2 mice, and two-stream analog joysticks can be attached at
  runtime. Existing `ps2-keyboard` and `gpio-keys` jobs remain as compatibility
  wrappers. Cursor-based applications launched on a dumb terminal now report
  the terminal limitation directly. Standardized 16 MiB targets on two 7 MiB
  OTA slots and a nearly 2 MiB internal FAT filesystem. Existing devices retain
  their installed partition layout through normal OTA updates; adopting the
  common `/flash` layout requires a full USB/factory flash and reformats that
  volume. Completed mirrored Python/Lua continuous-control, native-parameter,
  MIDI, and OSC bindings, including runtime diagnostics, typed binding
  management, validated MIDI transmission helpers, non-consuming receive
  subscriptions, CC scalar-stream management, OSC binding telemetry, and
  bounded OSC encoding and parameter dispatch.
- **4.8.15** — 2026-08-26 — Reduced idle runtime wakeups and consolidated boot,
  bus-capability, script-lifecycle, BLE-lifecycle, JSON scanning, safe file
  replacement, and shell-completion infrastructure. Shell completion now uses
  a compact indexed rule table while preserving the existing command surface.
- **4.8.14** — 2026-08-26 — Fixed Gateway Chat reconnect replay and room join
  state. Rejoins now send the greatest retained message ID and replay only newer
  messages; conversations open after the server confirms membership. Hardened
  Messaging/Inbox clearing and transport backpressure so stale notification
  links cannot target reused entries and queued provider state is preserved.
- **4.8.13** — 2026-08-25 — Added bounded OSC 1.0 over IPv4 UDP with automatic
  incoming Synth and Funcgen parameter addresses in native units or through an
  optional final `/normalized` component, immediate bundle support, optional
  peer filtering, and named outbound scalar-stream, sampled-event, and
  normalized-control bindings on user-selected OSC addresses. Incoming MIDI CC
  values can now be registered as bounded scalar streams and mapped through
  controls to native application parameters; `midi monitor` prints incoming CC
  and key identifiers for mapping. Fixed long shell diagnostics so command
  usage is not truncated before the prompt. Added
  volatile per-display terminal profiles for secondary and virtual displays,
  including live geometry redraw without changing input focus. Expanded SDSPI
  failure diagnostics with card-command and electrical-stage details, and
  corrected the default flavor selection for affected boards.
- **4.8.10** — 2026-08-23 — Added public MeshCore hashtag channels: names
  such as `#hansemesh` derive a compatible shared key without requiring a
  Base64 pre-shared key, while explicit keys remain available for private
  channels. Fixed conventional UTC-offset handling so values such as `UTC-8`
  and `UTC+5:30` now select the expected local time. Added bounded,
  same-origin persistent HTTP/TLS sessions for Python and Lua, with exact
  origin enforcement, redirect rejection, isolated request headers, automatic
  interpreter teardown, and safe pre-response retry for GET and HEAD. HTTP
  transmit buffers now grow to fit long request headers such as bearer tokens,
  and retained connections make repeated REST calls substantially faster.
- **4.8.9** — 2026-08-22 — Python and Lua scripts can now capture bounded
  signed 16-bit PCM blocks from the default audio input, including the native
  sample rate and channel format; capture also works in generic builds with
  runtime audio expansions. Installed Playground apps become direct shell
  commands named by their app IDs, run from their installed manifests without
  loading the catalog, and stay synchronized across installs, updates, and
  removals. Added bounded asynchronous HTTP streams for Python and Lua, with
  ordered response, header, data, completion, and error events suitable for
  long-lived responses such as SSE. Script TUI input fields can mask UTF-8 text
  while editing passwords and other secrets. The MeshCore EU868 radio profile
  now uses the required 32-symbol preamble, restoring RFM95 reception with
  compatible MeshCore nodes.
- **4.8.8** — 2026-08-21 — Added selectable Espressif Long Range PHY modes to
  the ESP-NOW Link transport. Use `phy=lr500` or `phy=lr250` on participating
  devices to trade throughput for additional receive sensitivity and range;
  `phy=normal` remains the default. `espnow status` reports the active PHY, and
  stopping the job restores the previous Wi-Fi protocol selection. Added a
  runtime SSD1683 expansion for the Waveshare 4.2-inch V2 400x300 monochrome
  e-paper module, with automatic partial updates, unchanged-frame suppression,
  and periodic full refreshes to limit ghosting. Custom SSD1683 boards can now
  select `EPD_SSD1683_PANEL_WAVESHARE_V2` explicitly. Added the M5Stack Unit
  CardKB as an I2C keyboard expansion at address `0x5f`; BLE, PS/2, and I2C
  keyboards now share one input path, and the status icon reports multiple
  connected keyboards. Boards without built-in SD hardware can attach an
  SDSPI expansion and mount removable FAT storage at `/sdcard` while internal
  flash remains `/`. `cat` now adds a trailing newline when necessary so the
  shell prompt starts on a new line.
- **4.8.7** — 2026-08-21 — Added a native ESP-IDF/lwIP WireGuard IPv4 client
  with `wireguard import`, `up`, `down`, `status`, and `forget` commands. It
  supports one peer, up to eight allowed-IP prefixes, split and full-tunnel
  routing, optional tunnel DNS, Wi-Fi address-change reconnection, and
  light-sleep recovery. Full tunnels default to fail-closed leak protection;
  split tunnels default to fail-open, and either policy can be selected
  explicitly. Profiles are validated without printing key material, temporary
  secrets are wiped, handshake timestamps remain replay-safe without
  synchronized wall time, and the encrypted endpoint remains bound to Wi-Fi.
  The WireGuard worker is now created only while the tunnel is requested,
  uses the PSRAM-aware task policy where safe, and releases its task memory and
  active in-memory profile on `wireguard down`. BLE keyboard resume completes
  before WireGuard restarts after light sleep. SSH display sessions again keep
  independent local and remote text buffers; switching sessions restores the
  correct scrollback, and closing SSH returns directly to the SolarOS prompt
  without requiring an extra Enter. UART and USB CDC SSH sessions retain shared
  port scrollback.
- **4.8.6** — 2026-08-20 — Corrected italic and bold-italic font generation so
  glyph overhangs no longer lose their top-right corners at any supported text
  size. `Ctrl+V` now pastes the shared SolarOS clipboard into shell input without
  executing pasted text. Chat now uses separate Channels and Chat tabs; selecting
  a known gateway room joins it automatically before opening the conversation.
  Notes keeps the selection on the next active item after completing one, has a
  persistent help bar, can tidy all completed items, moves whole categories with
  shifted arrows, and retains its cursor while adding or editing an item. Added
  shared TUI screen layout, title, tab, help, UTF-8 input, cell, and list-navigation
  helpers across native applications and configuration TUIs, with corresponding
  high-level Python and Lua APIs. The display terminal now uses its final complete
  text row and leaves any remaining vertical space below it.
- **4.8.5** — 2026-08-20 — Added suspend mode: the primary display turns off,
  the effective power profile becomes `lowpower`, and background jobs, radios,
  Inbox handling, and audio continue. A second KEY short press resumes the
  display and restores the selected profile. Added persistent
  `setterm powerkey sleep|suspend` configuration and matching Setterm TUI,
  commands, completion, and diagnostics. New or cleared configurations now
  default to the `performance` profile, suspend as the KEY action, and Inbox
  notification sound enabled on audio-capable boards. New terminals default to
  the `compact` font and text size `16`; existing saved display preferences are
  preserved.
- **4.8.4** — 2026-08-20 — MicroPython embed generation is pinned and
  reproducible, including the SolarOS qstr and port overrides. Python now uses
  the port-compatible `EXTRA` language profile, with f-strings, sets,
  properties, descriptors, additional built-ins, and the `array`, `cmath`,
  `collections`, `errno`, `math`, and `struct` modules. Added mirrored,
  cancellation-aware `solaros.http` Python and Lua bindings for bounded HTTP
  GET, POST, PUT, PATCH, DELETE, HEAD, redirects, headers, and binary bodies.
  Added the selected `json`, `binascii`, `hashlib`, and `random` standard
  modules, including SHA-256 and hardware-seeded non-cryptographic randomness.
  Added SolarOS-backed `open()` text and binary streams plus external `.py`,
  `.mpy`, and package imports rooted at the script directory or preferred
  storage. Added mirrored, synchronous managed TCP, UDP, WebSocket, and secure
  WebSocket clients with interpreter-owned handles, bounded blocking,
  cancellation checkpoints, automatic teardown, and explicit per-runtime,
  global, timeout, and transfer limits. Python and Lua service modules now
  expand from one package-gated registration descriptor, including aliases,
  constants, and nested HID tables, so their public APIs cannot drift as typed
  bindings are extended. Native Agent scripting lookups now search bounded,
  task-specific sections of the complete firmware-matched Python and Lua
  manuals, with generated zero-copy indexes and retrieval coverage for every
  shared service. MicroPython now initializes the `EXTRA` profile's C-stack
  limit from the current FreeRTOS task, restoring REPL and Agent script
  execution while preserving recursion-depth protection. Native signed and
  unsigned 64-bit values that fit MicroPython's immediate integer range now
  convert without requiring long-integer support, restoring `solaros.http`
  response dictionaries, `solaros.uptime_ms()`, and small DSP dot products.
  Board capability output now uses one checked capacity and includes the full
  Waveshare sensor list. Enter no longer key-repeats, preventing a short Python
  app from submitting an empty command after it returns to the shell prompt.
- **4.8.3** — 2026-08-12 — Gateway Chat now uses the global SolarOS user and
  hostname identity instead of a separate saved username. Added CRC-verified
  NVS backup and restore to disk with `/.solar/nvs.bin` as the default file.
- **4.8.2** — 2026-08-12 — Synth now adapts to compact OLED and LCD targets
  with a parameter HUD, large values, level bars, live waveform and
  wavetable graphs, single-slot preset browsing, and immediate feedback from
  external control bindings. Added a runtime PCM5102A I2S expansion that
  registers a stereo audio device and exclusive playback stream. Runtime audio
  outputs now follow shared global volume, and bounded sink writes improve PCM
  playback reliability. Synth correctly highlights MIDI notes, prioritizes
  note input over compact-display refreshes, and no longer rewrites the custom
  wavetable when switching tabs. Named I2C buses can change speed at
  runtime from the `i2c` command or IO. Help and Flash trees start folded and
  retain their navigation state; Flash can delete cached artifacts. Files shows
  measured transaction progress, restores the directory just exited, and lets
  `Esc` cancel copy, move, or recursive delete without closing the app. Port
  shells coalesce line redraws so typing over Telnet keeps a stable cursor.
- **4.7.6** — 2026-08-10 — Added `funcgen`, an audio function generator with
  GUI/TUI interfaces, a live oscilloscope, selectable runtime playback streams,
  six waveform shapes, amplitude and pulse-width controls, and repeating
  frequency sweeps. Every adjustable control is available through the shared
  parameter/control-binding system. Added the focused `rover-synth` flavor for
  BLE/MIDI-controlled Synth with an attached LEDC PWM audio output. BLE keyboard
  pairing and forgetting now wait for an active HID open to finish, preventing
  connected keyboards without input and disconnect-time resets.
- **4.7.5** — 2026-08-10 — Mixed-interface applications now accept `--tui`
  to force their text interface on a graphical shell. This applies to Calc,
  Player, WebRadio, and Recorder. Added an ESP-NOW transport for SolarOS Link,
  with a managed background job, persistent and learned peer mappings, Wi-Fi
  channel coexistence, shell diagnostics, and completion. Wi-Fi driver runtime
  configuration no longer duplicates SolarOS profiles in the shared NVS
  partition, so a full NVS partition cannot block SoftAP or ESP-NOW startup.
- **4.7.4** — 2026-08-10 — Display-capable systems now allocate port-shell
  workers on demand, leaving the 16 KiB shell stack available until a UART or
  USB CDC shell is opened. Headless systems retain a reserved worker for their
  primary interactive console. Synth is now available on headless systems with
  runtime audio outputs and supports `synth --headless` for operation without
  its graphical interface.
- **4.7.3** — 2026-08-10 — Added `recorder`, an interactive GUI/TUI WAV
  recorder with capture-stream selection, mono/stereo recording, selectable
  sample rate and resolution, hardware input gain, output volume, live
  monitoring, pause/stop/playback controls, automatic filenames, an integrated
  folder browser, persistent settings, and cassette, oscilloscope, and spectrum
  views. Player, WebRadio, and Recorder now share standard graphical media
  controls. WAV playback converts channel count and sample rate to the selected
  output stream.
- **4.7.1** — 2026-08-09 — Added a persistent `setterm statusbar show|hide`
  setting. Hiding the graphical shell status bar gives its space to terminal
  rows; the default remains `show` when NVS has no saved setting.
- **4.6.28** — 2026-08-09 — Added `player`, an interactive WAV and MP3 player
  with a persistent playlist, file browser, GUI, and simple TUI. It supports
  pause, volume, automatic advance, background playback, and cassette,
  oscilloscope, and spectrum visualizers. WAV and MP3 files now open in Player.
- **4.6.27** — 2026-08-09 — `aplay` and `arecord` now work as normal
  command-line applications and return to the existing prompt when finished.
  `aplay` plays one file and can be stopped with `Esc`; `arecord` records until
  stopped when no duration is specified.
- **4.6.26** — 2026-08-09 — Added WebRadio with direct MP3 streaming, a
  persistent editable station catalog, GUI and TUI interfaces, volume and
  channel controls, background playback, and oscilloscope and spectrum
  visualizers. The initial catalog includes eight Nightride.fm stations.
- **4.6.25** — 2026-08-09 — Separated generic audio-device discovery from
  built-in board audio and reusable compressed-audio codecs. Audio apps now
  select dynamically registered input and output endpoints, allowing them to
  remain available on headless boards for hot-attached audio expansions while
  board codec and I2S dependencies remain hardware-gated. Moved minimp3 behind
  an incremental decoder API that file players and future network audio sources
  can share. Added endpoint volume operations, headless package coverage, codec
  tests, and updated audio, Synth, messaging, package, and app documentation.
- **4.6.24** — 2026-08-09 — Replaced the fixed scalar-stream catalog with the
  dynamic typed `service.streams` registry for scalar, event, byte, and PCM
  audio endpoints, including direction, sharing, provider/device metadata,
  ownership, format discovery, and transfer telemetry. GPIO, ADC, battery,
  environment sensors, runtime ports, microphone levels, and board audio now
  register their available endpoints at runtime. Added generic audio-device
  discovery with `audio0.capture` and `audio0.playback`; Synth, WAV/MP3
  playback, WAV recording, and raw DAQ audio capture now use those streams.
  The registry state lives in PSRAM while synchronization and audio/DMA state
  remain internal, recovering 10,752 bytes of internal SRAM. Updated shell
  diagnostics, completion, packages, manuals, and host coverage.
- **4.6.23** — 2026-08-09 — Synth now uses shared DSP block-level PCM analysis
  for oscilloscope scaling and publishes DSP-derived peak and RMS telemetry.
- **4.6.22** — 2026-08-09 — Added the shared fixed-point DSP service with
  native, Python, and Lua APIs.
- **4.6.21** — 2026-08-09 — Added persistent `setterm startup flash|sd`
  selection for the boot `.shell/startup` source. Internal flash is the default,
  including after `nvs clear`; SD-capable boards can explicitly select the SD
  copy without silently falling back between volumes. Added matching Setterm
  TUI controls, shell completion, resolved-path status, and documentation.
- **4.6.18** — 2026-08-08 — Added universal continuous controls for scalar
  streams, native app parameters, MIDI CC targets, and Python/Lua scripts;
  Synth now exposes its tunable sound controls through the shared contract.
- **4.6.16** — 2026-08-08 — Added bidirectional MIDI expansion buses and MIDI
  keyboard control to `synth`.
- **4.6.15** — 2026-08-08 — Added mono mode with glide to `synth` and released
  audio-driver memory when synth streams close.
- **4.6.14** — 2026-08-08 — Added factory and persistent user presets to
  `synth`.
- **4.6.13** — 2026-08-08 — Removed unintended `synth` filter saturation and
  added a tunable second oscillator.
- **4.6.12** — 2026-08-08 — Added native sine-wave playback and a Supersaw
  starting shape to the `synth` wavetable editor.
- **4.6.11** — 2026-08-08 — Added a resonant low-pass filter with a dedicated
  graphical filter-envelope tab to `synth`.
- **4.6.10** — 2026-08-08 — Added a graphical waveform-editor tab to `synth`
  with selectable resolution, baseline shapes, brush editing, smoothing,
  normalization, undo, immediate custom-wavetable playback, and smooth
  polyphonic voice transitions.
- **4.6.9** — 2026-08-07 — Added an eight-voice native synthesizer with a
  physical-key piano, waveform and ADSR controls, envelope graph, oscilloscope,
  and global volume control. Added matching Python and Lua APIs, including
  cooperative sequencer timing, and fixed oscillator clipping.
- **4.6.8** — Added transparent packed 1-bit bitmap and sprite drawing to the
  Python and Lua `solaros.gfx` APIs. Both runtimes expose `gfx.bitmap(...)` and
  its `gfx.sprite(...)` alias for reflective-display-friendly pixel art. Added
  `solaros.ssh_keys.public_key()` to both runtimes so scripts can share the
  default OpenSSH public key without access to private key material. Added
  bounded `solaros.storage.read_file(...)` access to both scripting runtimes.
  `playground run ID [ARG...]` now forwards script arguments to Python and Lua.
  Playground recognizes the canonical forwarded `--file PATH` script option
  and completes its paths. Shell completion now expands all fixed tokens in
  multi-token aliases.
- **4.6.7** — 2026-08-07 — Fixed `displayd` browser keyboard lag and event
  reordering by queueing input in the browser and sending ordered batches.
  Corrected the Elecrow rotary wheel direction mapping and made all three
  rotary controls emit one debounced key event on release, preventing slow
  e-paper refreshes from leaving Enter in a repeating state. The rotary press
  now uses the canonical Enter key mapping. Removed the top help bar from
  `files --launcher` while retaining its empty first row. Added `Alt+Right` and
  `Alt+Left` shortcuts, accepting either Alt key including AltGr, for cycling
  forward and backward through sessions on the locally focused display. Fixed
  German-layout AltGr translation so `AltGr+Tab` also cycles forward. Added
  `reader --pager`, where Up and Down use row-aware page navigation and retain
  the final visible layout row as the first row of the next page; Page Up and
  Page Down use the same precise overlap. Files launcher mode automatically
  uses pager mode for documents associated with Reader.
- **4.6.6** — 2026-08-06 — Added the `gpio-keys` job for mapping runtime-safe,
  active-low pull-up GPIO buttons to debounced keyboard presses through the
  normal SolarOS input dispatcher. Mappings can be supplied inline or loaded
  from a file, claim their pins atomically as `job:gpio-keys`, appear
  canonically in the IO application, and release cleanly when stopped. The job
  is included in the hardware-jobs group and all Rover flavors. Added a 10 px
  terminal text size, including regular,
  bold, italic, and bold-italic faces. The new size is available through
  `setterm textsize 10`, shell completion, the Setterm TUI, and the Edit and
  Hexedit text-size controls. Existing saved terminal text-size values remain
  compatible. Reworked local hardware input around a generic structured key
  service with press, release, held-state, modifiers, HID usage identity, and a
  shared repeat policy. BLE keyboards, fixed buttons, `gpio-keys`, joysticks,
  and ADC D-pads now use that service; existing text applications retain
  character input compatibility. Game Boy now consumes generic held state, so
  non-BLE controls support simultaneous buttons and release tracking too.
  Added named, exclusive PS/2 buses and the `ps2-keyboard` job. Runtime bus
  definitions claim CLOCK and DATA pins through the normal resource registry,
  appear in `io`, and can be restored from startup scripts. The receive driver
  validates start, odd-parity, and stop bits in a GPIO edge ISR; the job decodes
  scan-code set 2 and publishes canonical HID transitions through the generic
  input service. Python and Lua can create and inspect PS/2 buses too. BLE HID
  keyboard decoding now accepts both seven-byte report-protocol and eight-byte
  boot reports and keeps composite-device report streams separate before
  publishing their aggregate key state.
- **4.6.5** — 2026-08-06 — Added the focused `rover-retro` flavor for running
  the Game Boy emulator on the Freenove ESP32-WROVER v3.0 composite target. It
  uses the normal system-service baseline with BLE, SD, UART ports, hardware
  I/O, filesystem and maintenance apps, Log, Bridge, Wi-Fi, and SSH/SCP clients,
  while keeping the remaining network stack, expansion drivers, scripting, and
  unrelated application groups disabled.
  Game Boy now supports Rover's full 384x288 PAL canvas through an asynchronous
  direct XBM-to-scanout path with field-boundary swaps. It can compile without
  the synth dependency;
  Rover uses Peanut-GB's silent register path because composite scanout owns
  I2S0, while Waveshare `retro` retains the MiniGB APU and shared synth output.
  The 320x200 composite mode remains too short for the emulator's 320x288 image.
- **4.6.4** — 2026-08-06 — Replaced the Freenove `composite` flavor with the
  expansion-capable `rover`, `rover-python`, and `rover-lua` family. All three
  include the writing suite, networking, media, utilities, the log job, and the
  Bridge job while omitting OTA, battery monitoring, DAQ, SUMP, and the
  internal-memory-sensitive Logic app. The base Rover flavor includes games;
  the scripting variants instead add only their selected interpreter. Agent
  remains excluded because its runtime memory requirements are not viable on
  this configuration. Moved 11.7 KiB of
  persistent foreground-application state from internal SRAM to PSRAM, giving
  background jobs such as `telnetd` enough internal memory to start reliably.
- **4.6.3** — 2026-08-05 — Added `files --launcher`, a read-only single-pane
  startup menu that hides dot-prefixed entries and uses the full terminal
  height without the file-operation bars. File-opening associations now live
  in the installed app registry, including `.gb` ROMs for `gameboy`. Added
  `.sh` shell-script recognition in Files and direct shell execution through
  paths such as `./somescript.sh`. Added the initial Freenove ESP32-WROVER v3.0
  board target and its 4 MB, serial-installed `composite` Writerdeck flavor.
  Added its 384x288 monochrome PAL 625/50 display backend on GPIO25, using the
  ESP32 DAC, I2S0 DMA, field-boundary framebuffer swaps, and timing adapted from
  LovyanGFX. Added an optional centered 320x200 PAL safe-area build mode for
  small composite displays and a 240 MHz board CPU floor for stable scanout.
  Assigned the active-low GPIO0 BOOT buttons as SolarOS KEY inputs on the
  Freenove WROVER and ESP32-S3-DevKitC-1 targets. Released the unsupported
  Freenove camera signal pins for runtime GPIO, ADC, and PWM use while keeping
  GPIO25 reserved for PAL composite output.
  Virtual displays now inherit the board's main display dimensions; headless
  boards retain the 400x300 fallback. Fixed `df` listing internal flash twice
  on SD-capable boards.
- **4.6.2** — 2026-08-05 — Fixed foreground application path arguments so
  relative files are resolved from the current shell directory before the app
  session starts. This now covers editors, readers, scripts, audio, images,
  Game Boy ROMs, plots, downloads, and agent script files; `files [path]` also
  starts from the requested path, while manual references and remote SCP paths
  remain unchanged.
- **4.6.0** — 2026-08-04 — Added an experimental original Game Boy (DMG)
  emulator to the `retro` flavor for SolarTerm (Waveshare ESP32-S3-RLCD-4.2). It loads
  ROMs into PSRAM, persists cartridge RAM in adjacent `.sav` files, supports
  held and simultaneous controls from the BLE HID key state, and renders the
  MiniGB APU through the shared synth and audio services. Emulation, audio, and
  the RLCD presenter run independently; the presenter uses the panel's
  high-refresh mode and drops stale frames rather than blocking the core. The
  shell completes ROM paths after `gameboy`.
- **4.5.8** — 2026-08-04 — Replaced the variable-frequency power modes with
  four fixed operating profiles: 240 MHz `performance`, 160 MHz `balanced`,
  160 MHz light-sleep `battery`, and 80 MHz light-sleep `lowpower`. Added the
  reusable single-client synth service for bounded real-time stereo PCM
  rendering through the audio service, including owner and timing telemetry.
- **4.5.7** — 2026-08-04 — Made Notes insert new items at the selected position
  while keeping completed items in the Done section. Added a bounded
  asynchronous tone queue with shell, Python, and Lua controls, plus a
  persistent opt-in Inbox notification sound that coalesces bursts and remains
  disabled by default.
- **4.5.6** — 2026-08-03 — Generalized `com` from named UART buses to all
  bidirectional SolarOS byte-stream ports, including peer-bound Link virtual
  serial ports. Port completion now includes virtual ports, ownership errors
  identify the current consumer, and idle nonblocking reads no longer close the
  terminal.
- **4.5.5** — 2026-08-03 — Added peer-bound SolarOS Link streams that register
  as normal virtual serial ports. Link streams add session epochs, ordered
  segmentation, acknowledgements, retransmission, bounded buffering,
  backpressure, reconnect detection, shell commands, status, and completion.
  Stream protocol v2 uses piggybacked acknowledgements, response-before-ACK
  scheduling, short stream polling, and jittered retries so interactive shell
  echoes take a reliable two-frame fast path without half-duplex radio bursts
  colliding with the peer.
  Virtual ports can host normal port shells or connect to physical serial ports
  through the existing `bridge` job.
- **4.5.4** — 2026-08-03 — Refactored messaging boundaries: `chat` is now a
  provider-neutral view with optional gateway, MeshCore, Link, or exact
  conversation selection; gateway configuration and room controls moved to
  the `gateway` command; and the gateway-only worker is named `gateway-sync`.
  Added visible `outbox` and
  `messages outbox` controls for pending sends, clarified compact internal
  history versus Inbox notifications, and prevented Link message identities
  from colliding after a radio-link restart.
- **4.5.3** — 2026-08-03 — Renamed the persistent-storage shell command from
  `sd` to `disk`, so the same status, block listing, mount, and unmount surface
  covers internal flash and removable media. Added guarded FAT formatting with
  `disk format <flash|sd0|sd0pN> --force`; formatting requires an unmounted
  target, and non-empty internal flash is never reformatted automatically after
  a mount failure.
- **4.5.0** — 2026-08-02 — Added `writer`, a resumable graphical Markdown
  editor with hybrid source reveal: inactive blocks stay formatted while the
  active or selected blocks expose their exact Markdown. Added PSRAM-backed
  UTF-8 editing up to 256 KiB, bounded undo/redo, shared clipboard,
  find/replace, formatting controls, source-aware vertical navigation, and a
  blinking cursor. Saves use verified staged replacement with rollback, while
  recovery snapshots preserve cursor, scroll, and zoom state after interruption.
- **4.4.13** — 2026-08-01 — Added `calc`, a bounded scientific calculator with
  variables, one-argument functions, worksheet save/load, and a Desmos-style
  expression-and-plot view on graphical displays. Its expression editor uses a
  white background and a thin active-row outline to keep small text legible.
  The same app provides an interactive text REPL and `calc -e` one-shot
  evaluation on UART, USB CDC, Telnet, and other text-only shells.
- **4.4.12** — 2026-08-01 — Added a two-pane `hexedit` application with
  synchronized hexadecimal and ASCII editing. Extended `com` with optional
  hardware UART autobaud detection and an offset/hex/ASCII receive view while
  preserving its normal text-terminal mode, named-bus leasing, and display and
  port-shell support.
- **4.4.11** — 2026-08-01 — Added physical connector-layout views to the `io`
  application and shell commands, including compact board connectors and
  paged DevKit headers. Fixed SPI teardown for transient devices. Retained the
  working TinyUSB HID implementation as a dormant package excluded from
  standard builds because of its internal-SRAM cost, and restored the original
  USB Serial/JTAG FIFO sizing.
- **4.4.10** — 2026-07-31 — Fixed Wi-Fi and BLE radio recovery after light
  sleep, made long KEY presses replace the remembered BLE keyboard, added a
  NeoPixel expansion driver with Python and Lua bindings, added edge-triggered
  logic-analyzer capture, and let live plots request faster scheduler ticks.
- **4.4.9** — 2026-07-31 — Added an optional SolarOS Link provider for unified Chat. `radio-link
  ... chat=on` creates a broadcast conversation, discovers 32-bit Link source
  IDs as Contacts, projects incoming text without consuming the Link receive
  queue, sends packet-sized direct and broadcast text, and maps unicast
  acknowledgements and timeouts to delivery state.

- **4.4.8** — 2026-07-30 — The Agent app now exits with `Esc` as well as the
  app-exit key. SSH and SCP behave like normal command-line tools: they keep the
  current terminal contents, print their result inline, and return directly to
  the shell prompt. Playground now stores its catalog and applications in the
  visible `/playground` directory, and `playground delete` removes that
  directory, cleans up the legacy hidden location, and clears the loaded
  catalog while retaining source and storage preferences.
- **4.4.7** — 2026-07-30 — Applications and jobs can request scheduler ticks
  faster than the former fixed 25 ms cadence. Python and Lua scripts can use
  `solaros.tick_interval([ms])`, including `solaros.tick_interval(5)` for a
  5 ms cadence and `solaros.tick_interval(0)` to restore the default. The
  scheduler uses the fastest active request while preserving cooperative
  execution.
- **4.4.6** — 2026-07-30 — Fixed repeat Playground catalog refreshes on FAT
  filesystems, added a persistent flash/SD target shared by the catalog and
  default application installations, and made SD the default when available
  and no setting exists.
  The catalog tree and application details now use `i` to install or update and
  `u` to uninstall. Added `nvs status` for partition, entry, and namespace
  diagnostics, and `nvs clear` to erase all NVS-backed settings and reboot.
- **4.4.5** — 2026-07-30 — Added provider-neutral messaging, PSRAM-backed
  Contacts and Credentials services, bounded Conversations/Messages storage,
  offline provider outboxes, Inbox projection, live `messages` shell controls,
  safe Python/Lua APIs, and an offline-capable Chat client with live provider
  and contact identity handling. Added the pinned MeshCore companion provider
  with Ed25519/ECDH direct messaging, shared-key groups, ACK retries, discovery
  and trust enforcement, an RFM95-compatible adapter, an EU868 profile, a
  background job, and shell controls. Hardened MeshCore lifecycle transitions,
  contact-cache updates and blocking, credential persistence, memory use, and
  connected-device regression coverage.
- **4.4.4** — 2026-07-30 — Added transport-independent SolarOS Link v1 framing
  for text, binary, and acknowledgement messages with stable device IDs,
  broadcast delivery, CRC checks, bounded queues, duplicate suppression, and
  ACK tracking. The `radio-link` job and `link` shell commands provide managed
  packet-radio transport. The `bridge` job can now connect a bidirectional
  byte-stream port to an active Link for broadcast or acknowledged unicast
  traffic.
- **4.4.3** — 2026-07-30 — Added the RFM95W expansion driver with LoRa, FSK,
  GFSK, MSK, GMSK, and OOK modes, including packet and FIFO-stream operation,
  signal reporting, CRC, sync words, addressing, and Gaussian shaping. SPI
  devices now claim only their selected chip-select GPIO, leaving other
  candidates available for roles such as reset or data/command. Added atomic
  complete-radio profiles with built-in EU868 settings and eight persistent
  user profiles.
- **4.4.2** — 2026-07-29 — Reduced SD-card boot time by trusting the signed
  active manual catalog instead of reopening and hashing every previously
  verified Markdown page. Manual downloads and updates still verify the
  signature, archive, page sizes, and page hashes before activation.
- **4.4.1** — 2026-07-29 — Added resumable application sessions to UART, USB
  CDC, and network shells. `Ctrl+Z` suspends a resumable port application,
  `fg [id]` restores it on its owning terminal, and the global session list and
  close commands include port-owned applications. Child launches now suspend
  and return to Files or Playground correctly. Cross-shell creation, focus, and
  closure of display sessions remain unchanged. Port-session metadata and
  control queues prefer PSRAM and add no task stack per suspended app. SolarOS
  refuses to close the final interactive shell, and closing the current port
  shell no longer redraws a stale prompt before disconnecting. Closing a
  detached display application now restores a valid base context before its
  parent resumes, preventing a freed terminal from being drawn and rebooting
  the device. Playground now exits its top-level TUI with `Esc` and provides
  shell-usable `search`, `install`, and `run` subcommands with matching
  autocomplete and manual coverage. Install and run autocomplete streams
  installed application IDs directly from the loaded catalog without a second
  RAM cache. `playground run` now resolves the entry in the shell and launches
  Python or Lua directly instead of creating an intermediate Playground
  session. Opening the Playground TUI no longer refreshes an unavailable
  catalog automatically, so merely opening it never requires Wi-Fi. Successful
  refreshes now persist the catalog to flash; TUI startup and the new
  `playground reload` command load that local copy without network access.
- **4.4.0** — 2026-07-29 — Added Playground, a native foldable catalog browser
  for community Python and Lua applications. Users can search one configurable
  repository, inspect compatibility and installation state, verify and install
  hashed application archives to flash or SD, update or remove them, and launch
  the selected runtime. Added source selection in NVS, staged replacement,
  shell autocomplete, a package-aware manual entry, and the initial
  `solar_os_playground` repository contract with deterministic catalog/archive
  generation and Python/Lua examples. GitHub repository source URLs are
  normalized to their generated catalog, including values saved by 4.4.0.
- **4.3.20** — 2026-07-29 — Added an ASCII character-set mode for port-shell
  TUIs used through legacy serial terminals. `setterm charset ascii` and
  `session create shell ... --charset ascii` now replace Unicode box drawing,
  blocks, arrows, and punctuation with readable ASCII while leaving display
  sessions and UTF-8 terminals unchanged. Added matching autocomplete and
  Python/Lua session options.
- **4.3.19** — 2026-07-29 — Completed shell argument autocomplete across
  applications, commands, and job startup: app flags and values, filesystem
  operands, GPIO/logic inputs, manual references, and live conversation,
  inbox, expansion-device, port, display, stream, and job identifiers are now
  suggested where applicable. Added the previously omitted `gpio release`
  subcommand.
- **4.3.18** — 2026-07-29 — Extended `setterm palette normal|inverted` to the
  shared graphics palette so graphic apps reverse black, white, and dithered
  shades without framebuffer rewriting or controller inversion. Headless port
  shells can save the palette before an expansion-display session exists.
- **4.3.17** — 2026-07-29 — Added a persistent `setterm palette
  normal|inverted` setting that reverses terminal black and white independently
  of display-controller inversion modes.
- **4.3.16** — 2026-07-29 — Added `exit` to close the current UART, USB CDC, or
  telnet shell cleanly while leaving the built-in display shell active.
- **4.3.15** — 2026-07-29 — Added target-addressed foreground app creation
  with `session create <app> <display-target> [args...]`. Local BLE keyboard,
  board-button, joystick, and D-pad input now follows an explicit display focus
  instead of the globally foreground session; `session focus [display-target]`
  inspects or changes that assignment, and `Alt+Tab` cycles only sessions on
  the focused display. Port shells retain their own input while launching apps
  or display shells remotely. Suspended sessions no longer receive ticks or
  leak their terminal context into another app on the same display, preventing
  an auto-started display app and its backing shell from alternately rendering.
  Remote display-session creation and closure now run on the main scheduler
  rather than a telnet or port-shell task, preventing concurrent framebuffer
  and panel access from corrupting the built-in display during startup or
  teardown.
- **4.3.14** — 2026-07-29 — Gave the ESP32-S3-DevKitC-1-N16R8 two 6 MiB OTA
  slots and a nearly 4 MiB internal filesystem, replacing the 64 KiB shared
  layout so durable agent conversations and local files have practical space
  without an SD card. Fixed streamed agent responses in VT100 port shells by
  emitting CRLF newlines instead of staircase-producing bare line feeds. Made
  local-model tool use more reliable by exposing prompt-relevant operations,
  forbidding unverified success claims in the agent instructions, and feeding
  recoverable tool failures back to the model instead of aborting the request.
  Preserved prior tool results across stateless Chat Completions turns, stopped
  duplicate read-only tool loops, and accepted full-size streamed tool
  arguments from local OpenAI-compatible providers. Agent storage tools now
  resolve relative paths from the invoking shell directory, and tool failures
  show their concrete error name in the TUI. Clarified the exact
  `solaros_reference` argument shape for local models and stop advertising
  tools after the first repeated read-only call. Known policy-allowed tools
  requested outside the active schema set now activate for a schema-backed
  retry instead of failing the workflow. Added exact-path `storage_stat`
  inspection so file-existence questions do not misuse content search, and
  retry one empty stateless-provider turn instead of silently ending it.
  Restricted on-demand activation to declared workflow dependencies and made
  the distinction between exact-path metadata and content search explicit;
  path-like prompts now select `storage_stat` deterministically before fuzzy
  tool matching.
  (`bf4f600`, `6ed07f5`, `093ffac`)
- **4.3.13** — 2026-07-28 — Added bounded durable native-agent conversations
  in three flash or eight SD slots, with atomic checked records and explicit
  new/list/resume/delete operations,
  restored TUI transcripts, Responses continuation IDs, and bounded local
  history for Chat Completions. Added read-only native-agent workload
  inspection with centralized admission results, memory headroom, generations,
  failure reasons, and current resource claims. (`8de1c54`, `0374c24`,
  `8e3bdca`)
- **4.3.12** — 2026-07-28 — Raised the native agent's default tool budget to
  16 and configurable maximum to 32 calls, made the reserved final provider
  turn tool-free, and added per-request budget usage to `agent status`.
  (`281f45f`)
- **4.3.11** — 2026-07-28 — Made `doc/manual/` the comprehensive source shared
  by GitHub, the website, device help, and the native agent. Added the foldable
  `help` browser, `commands` and package-aware `man`, display-aware
  `reader`/`less` routing, and fail-safe exact-version updates through one
  catalog-authenticated manual archive with embedded fallback. (`10c39d2`)
- **4.3.10** — 2026-07-26 — Added the native resumable agent with OpenAI
  Responses reasoning, configurable tool policy and limits, progressive
  SolarOS-grounded tools, and safe script/storage development operations.
  Improved foreground switching and status rendering, and reduced Wi-Fi SRAM
  use. (`e7866d7`)
- **4.3.9** — 2026-07-26 — Moved device identity to NVS, added identity controls, and advertised the configured hostname over Wi-Fi. (`1acfe134`)
- **4.3.8** — 2026-07-26 — Improved job diagnostics with bold running rows, worker-stack requirements, and clearer waiting-versus-failed reporting; restored ODROID-GO IRAM headroom. (`0c73f0cd`, `f239ca6b`)
- **4.3.7** — 2026-07-25 — Added target-addressed routing to `displayd`. (`b9514e17`)
- **4.3.6** — 2026-07-24 — Bound display sessions to their parent framebuffers. (`9af40321`)
- **4.3.5** — 2026-07-24 — Added the `telnetd` background service. (`cc5f91ae`)
- **4.3.4** — 2026-07-24 — Marked the release that reserved internal executor stacks and queued background jobs under SRAM pressure. (`381277c7`)
- **4.3.3** — 2026-07-23 — Adopted a PSRAM-first allocation policy. (`ddd7865c`)
- **4.3.2** — 2026-07-22 — Added a reusable HTTP client service. (`d39e6c7b`)
- **4.3.1** — 2026-07-22 — Added the background chat client synchronizer. (`fb03fb7b`)
- **4.2.21** — 2026-07-21 — Cleaned up board metadata. (`ec4e9ee3`)
- **4.2.20** — 2026-07-20 — Completed adoption of the memory policy. (`cf83b313`)
- **4.2.14** — 2026-07-20 — Added cooperative-scheduling timing controls. (`17a6091d`)
- **4.2.13** — 2026-07-20 — Added paired creation and deletion helpers for external stacks. (`69bdb5bc`)
- **4.2.11** — 2026-07-20 — Added I/O autostart support that appends commands to the startup script. (`2bb7c5ca`)
- **4.2.10** — 2026-07-20 — Expanded expansion-command help and autocomplete. (`3f2afd3b`)
- **4.2.9** — 2026-07-20 — Added concurrency protection for buses. (`59de5c70`)
- **4.2.8** — 2026-07-20 — Added concurrency protection for services. (`3e6a860f`)
- **4.2.7** — 2026-07-19 — Added the I/O TUI. (`7e91364e`)
- **4.2.6** — 2026-07-19 — Kept UART descriptors registered and made them non-removable. (`f4970d73`)
- **4.2.5** — 2026-07-19 — Added named UART support. (`7d5dc797`)
- **4.2.4** — 2026-07-19 — Added a named OneWire backend and discovery. (`eab3a212`)
- **4.2.3** — 2026-07-19 — Consolidated board buses into one canonical `SOLAR_OS_BOARD_BUSES` table. (`9050aa84`)
- **4.2.2** — 2026-07-18 — Added board pin policies and atomic claim bundles. (`8c897a0c`)
- **4.2.1** — 2026-07-18 — Allowed the editor to run without PSRAM. (`be956343`)
- **4.2.0** — 2026-07-18 — Added explicit memory-allocation classes and guarded PSRAM fallback. (`398c8e36`)
- **4.1.3** — 2026-07-17 — Added the Inbox app. (`d0a1580a`)
- **4.1.2** — 2026-07-17 — Fixed startup handling and omitted icons on compact displays. (`4937eb17`)
- **4.1.1** — 2026-07-17 — Added SSD1306 and SH1106 OLED expansion-display support. (`2b8eaa28`)
- **4.1.0** — 2026-07-17 — Made internal flash the default storage when no SD card is present. (`7bc00877`)
- **4.0.0** — 2026-07-17 — Added CrowPanel 4.2-inch e-paper board support. (`f067859a`)

## 3.x

- **3.9.4** — 2026-07-16 — Changed the default OTA endpoint. (`73aed466`)
- **3.9.3** — 2026-07-14 — Applied capability gates to the Python and Lua APIs. (`46f0a8c2`)
- **3.9.2** — 2026-07-14 — Added OneWire bindings for Python and Lua. (`1697688b`)
- **3.9.1** — 2026-07-14 — Added OneWire support. (`821ab479`)
- **3.9.0** — 2026-07-14 — Added the SUMP job and Logic app. (`4a5ea682`)
- **3.8.4** — 2026-07-07 — Increased the maximum accepted OTA index size. (`921ecc54`)
- **3.8.3** — 2026-07-07 — Added wildcard support to SCP. (`02cc9c94`)
- **3.8.2** — 2026-07-07 — Added SD-card unmount support. (`859527d4`)
- **3.8.1** — 2026-07-07 — Published a documentation-only maintenance release. (`80aba5b2`)
- **3.8.0** — 2026-07-04 — Added SIMD engine API plumbing. (`5e4ac543`)
- **3.7.0** — 2026-07-03 — Split display targets. (`0b0f631a`)
- **3.6.1** — 2026-07-03 — Added terminal-capability handling to port shells. (`ca9d0dba`)
- **3.6.0** — 2026-07-02 — Cleaned up root-path and default-storage handling. (`4331013c`)
- **3.5.0** — 2026-07-02 — Added expansion capabilities and the expansion service. (`36e3356c`)
- **3.4.0** — 2026-06-30 — Added D-pad support. (`f79f8d30`)
- **3.3.1** — 2026-07-01 — Fixed I2S DMA allocation. (`f806023e`)
- **3.3.0** — 2026-06-29 — Added RAMFS. (`51875f03`)
- **3.2.0** — 2026-06-29 — Restored child-session support. (`78215a4b`)
- **3.1.0** — 2026-06-29 — Added the Telnet foreground app. (`b21ad0c0`)
- **3.0.0** — 2026-06-29 — Added TUI caching. (`9a67767a`)

## 2.x

- **2.9.8** — 2026-06-29 — Added package-tree output. (`8641b601`)
- **2.9.7** — 2026-06-28 — Added note categories. (`4eae673e`)
- **2.9.6** — 2026-06-28 — Changed SCP's default-target behavior. (`097579e2`)
- **2.9.5** — 2026-06-28 — Added filename tab completion. (`b459c7ff`)
- **2.9.4** — 2026-06-28 — Closed SSH session requests when setup fails. (`93989048`)
- **2.9.3** — 2026-06-28 — Exposed the graphics capability to Lua and Python. (`231382b1`)
- **2.9.2** — 2026-06-27 — Adjusted OTA task stack sizing. (`bd616761`)
- **2.9.1** — 2026-06-27 — Reduced OTA heap pressure and adjusted the shell stack. (`288aed73`)
- **2.9.0** — 2026-06-27 — Added cooperative foreground sessions. (`f5d7cac4`)
- **2.8.0** — 2026-06-27 — Added power management. (`db30d271`)
- **2.7.3** — 2026-06-27 — Shut down the radio before sleep. (`2b822b57`)
- **2.7.2** — 2026-06-27 — Added shell terminal probes. (`e1cd39e5`)
- **2.7.1** — 2026-06-27 — Allowed SSH to run without storage. (`9cd7509a`)
- **2.7.0** — 2026-06-27 — Added the JSON service. (`633ee69e`)
- **2.6.1** — 2026-06-27 — Added OTA schemas. (`71f3b6d1`)
- **2.6.0** — 2026-06-27 — Added the board-capability layer. (`0c04bf46`)
- **2.5.1** — 2026-06-27 — Added the item editor to Notes. (`8646a2a3`)
- **2.5.0** — 2026-06-26 — Added the Files commander app. (`a477d815`)
- **2.4.2** — 2026-06-26 — Added the splash screen. (`d90f79cb`)
- **2.4.1** — 2026-06-26 — Added the document asset provider. (`2fa610ec`)
- **2.4.0** — 2026-06-26 — Added ZIP support. (`1460d9ac`)
- **2.3.0** — 2026-06-25 — Added the Xfer app. (`46aea50f`)
- **2.2.1** — 2026-06-25 — Added the Notes app. (`47ef9b7d`)
- **2.2.0** — 2026-06-24 — Added the Plot app. (`8fcf2c1e`)
- **2.1.1** — 2026-06-24 — Returned to single BLE-keyboard support. (`5bea632a`)
- **2.1.0** — 2026-06-24 — Added the Sheet app. (`986e9ab2`)
- **2.0.1** — 2026-06-24 — Added multistream data acquisition. (`5095c8e2`)
- **2.0.0** — 2026-06-24 — Added the stream service and data-acquisition job. (`218fd988`)

## 1.x

- **1.9.8** — 2026-06-24 — Added deep-shell support. (`fa18b979`)
- **1.9.7** — 2026-06-24 — Added remembered Wi-Fi networks. (`685456cf`)
- **1.9.6** — 2026-06-24 — Added monochrome xterm handling for SSH. (`87b88bf2`)
- **1.9.5** — 2026-06-24 — Added the battery monitor. (`2e818541`)
- **1.9.4** — 2026-06-24 — Fixed UART status reporting. (`37385638`)
- **1.9.3** — 2026-06-24 — Integrated Lua and BLE support. (`840d2916`)
- **1.9.0** — 2026-06-23 — Added the Lua REPL. (`1980162f`)
- **1.8.0** — 2026-06-23 — Added the power service and shell controls. (`a35fd558`)
- **1.7.5** — 2026-06-23 — Made OTA updates flavor-aware. (`a817bc5d`)
- **1.7.0** — 2026-06-23 — Added build packaging and firmware flavors. (`b068e725`)
- **1.6.0** — 2026-06-23 — Added MP3 playback. (`4c933216`)
- **1.5.0** — 2026-06-23 — Added the web browser. (`a2878970`)
- **1.4.1** — 2026-06-22 — Optimized the chat app and service. (`dc0d4c7f`)
- **1.4.0** — 2026-06-22 — Added the initial work-in-progress chat gateway. (`795c39cb`)
- **1.3.1** — 2026-06-22 — Fixed battery charge-state reporting. (`72582901`)
- **1.3.0** — 2026-06-22 — Added the MQTT service and shell/Python integration. (`52076d78`)
- **1.2.1** — 2026-06-22 — Added global audio-level control. (`e87a53b8`)
- **1.2.0** — 2026-06-21 — Added the memory service and integrated it with the shell, Python runtime, and SLIP job. (`d779a790`)
- **1.1.0** — 2026-06-21 — Added the SLIP background job. (`cdb85cb6`)
- **1.0.0** — 2026-06-21 — Established the initial SolarOS firmware, services, shell, apps, jobs, MicroPython runtime, and Waveshare ESP32-S3 RLCD board support. (`7ab94ab9`)
