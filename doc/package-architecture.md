# Package architecture

Maintainer reference for package ownership and service boundaries. For choosing
firmware features and building an image, see the
[packages and flavors user guide](manual/packages.md).

## Build reference

Package definitions live in `packages/solar_os_packages.toml`; flavor files
normally select groups. The following rules apply when maintaining these build
files.

## Ownership Rules

- `bootstrap` is immutable and contains only the runtime and shell needed to
  start SolarOS. A flavor cannot disable its members. On ESP32-S3, ESP32-P4 and ESP32-S31
  boards with PSRAM it also contains the native-module loader service and its `load`
  maintainer command, plus signed-catalog installation through `pkg`; target
  and capability pruning remove those services from other boards.
- Native module manifests and signed catalogs carry an explicit `app`, `job`,
  `driver`, or `library` type. Each type has a versioned runtime contract. Installed
  artifacts use separate `/modules/apps`, `/modules/jobs`, and
  `/modules/drivers`, and `/modules/libraries` namespaces. Application modules run synchronously and
  unload; jobs and drivers remain resident while their callbacks are
  registered. Libraries load on first acquisition and remain resident until
  unloaded; leases protect their API while consumers use it. See
  [Native libraries](manual/native-library.md). A per-entry lifecycle ABI is distinct
  from the native host ABI.
- The immutable bootstrap and the small set of packages marked `core = true`
  supply the runtime, shell, system ABI, and package installation on supported
  targets. Core includes the wired CDC console on eligible boards and the OTA
  service on OTA layouts. The resolver adds their dependencies and the board's
  required packages. Flavors select optional services, apps, jobs, engines and
  expansion drivers. `flavors/core.toml` selects no additional groups.
- Shell commands and interactive frontends belong to `core_shell`. Each
  frontend is gated by its service's availability; service packages own the
  backend implementation independently of the shell.
- `layouts` restricts a package to physical update layouts. The OTA service is
  available in OTA layouts; single-image layouts remove it and its dependants.
- Groups are selection shortcuts only. They cannot own source files or ESP-IDF
  component requirements.
- Every source file and component requirement belongs to a package.
- A driver package can declare its compatible ESP-IDF MCU targets. Target
  pruning occurs before board-capability pruning, so classic ESP32 and ESP32-S3
  implementations are selected before connector and peripheral capabilities
  are considered.
- Expansion-driver symbols belong to their driver packages. The flavor
  generator emits the registry from that metadata; the generic expansion
  service does not include individual drivers behind package `#if` blocks.
- A package lists other packages it needs with `depends`. Enabling an app or job
  automatically enables its transitive dependencies. Explicitly disabling a
  required package is an error.
- Board capability pruning is applied to the resolved graph. If a dependency is
  unavailable, its dependants are removed as well.
- A board can require packages that implement inseparable onboard hardware.
  These packages and their dependencies are enabled in every flavor before
  capability pruning; generation fails if the board cannot support them. For
  example, TTGO VGA32 v1.4 requires the PS/2 keyboard expansion driver used by
  its default `keyboard0` attachment. Built-in defaults are fixed attachment
  instances, not a separate copy of the controller driver.

Groups are the user-facing feature units shared by flavor TOML files and the
configurator. They are deliberately granular: examples include `http_client`,
`ftp`, `logging`, `invaders`, `pcm1808`, and `st7305`. Categories such as
Networking, Maintenance, Games, and Expansion hardware only organize the
configurator; categories cannot be selected and do not appear in a flavor.
The `full` flavor selects USB HID device reports through the hidden `usb_hid`
group on boards with a compatible USB device port.

Groups can contain more than one package when users reasonably perceive one
feature. For example, `ssh` includes the SSH and SCP clients, while `ftp`
includes the client and its server job. Package dependencies can add services
and other internal support automatically. Those packages remain implementation
details rather than becoming additional choices.

The `launcher` group selects the native graphical launcher and its JSON parser.
Board capability pruning removes it from builds without graphics. Its mutable
configuration and item state remain cold until the app starts.

The `image_viewer` and `sketch` groups select the two media applications. View
requires graphics and PSRAM for large decoded images. Sketch requires graphics
but has no pointer or PSRAM capability gate: it uses a compact two-bit canvas
and discovers absolute or relative pointers at runtime. Its PNG decoder and
shared storage browser are package dependencies, while mutable app and canvas
state remain cold until the app starts. The four-shade canvas is converted into
a cold-allocated monochrome XBM buffer for one opaque graphics blit per redraw.

The `invaders` group selects the built-in Invaders game. Game Boy and Apple II
are installed as [external foreground apps](manual/native-app.md) through the module
catalog and require native-module support in the firmware. They do not add
firmware flavor groups.

## Native module MCU compatibility

CID publishes target-specific artifacts from the `targets` array in each
module manifest. The ESP32-S3 catalog lives at the firmware version's root;
ESP32-P4 and ESP32-S31 catalogs use the `esp32p4/` and `esp32s31/`
subdirectories. Each catalog is signed independently. Classic ESP32 has no
native ELF loader.

The following inventory covers the official modules, including supervised
community packages. Compatibility here means that a target artifact can be
built and passes native ELF validation. Installation also requires firmware
with the native-module service, executable PSRAM, the declared host services,
and the module's board capabilities. In particular, graphical foreground apps
require a display, and the Himax provider requires the HX6538 camera for use.
The Seeed ePaper 101 firmware provides the native loader and executable PSRAM
for ESP32-S31 artifacts.

| Modules | ESP32-S3 | ESP32-P4 / ESP32-S31 |
| --- | --- | --- |
| `hello` | Supported | Supported |
| `amiga`, `apple2`, `c64`, `gameboy`, `mac`, `tiny386` | Supported | Supported |
| `emotion`, `processor-himax`, `lua`, `robot`, `git`, `aogmaneo`, `jet` | Supported | Supported |
| `uxn`, `uxncli` | Supported | Supported |
| `cc`, `tinycc` | Supported | RV32 ELF writer available; requires an ILP32F code generator and target SDK support |
| `livescript` | Supported | Xtensa code generator; requires a RISC-V backend |
| `espdl` | Supported | Requires position-independent builds of the engine and FbsModel dependency |
| `messaging-meshcore`, `meshcore`, `meshcore-worker`, `meshcore-ble-worker` | Supported | Supported |
| `messaging-reticulum`, `reticulum`, `reticulum-worker` | Supported | Supported |

RISC-V native modules link position-independent code, with private integer
arithmetic and integer-to-float compiler helpers where needed.
`scripts/build_riscv_module_runtime.py` builds and caches position-independent
Newlib C/math archives, GCC software floating-point routines, `libstdc++`, and
the exception unwinder from the matching, pinned Espressif toolchain source
revisions. Modules link these private archives when needed. The listed S3-only
modules retain their existing target declarations until their RISC-V artifacts
pass the same validation. The ESP-DL dependency distributes FbsModel as
target-specific static archives. Its RV32 archives contain absolute instruction
relocations that cannot be linked into the current native shared ELF format.
Built-in components are independently selected by the firmware package resolver.
The ESP-DL provider is maintained in [solaros-espdl](https://github.com/vulcanlogic/solaros-espdl).
The generic inference service and public provider ABI remain in the firmware;
native module linker scripts and validation are shared through `scripts/native_module`.
Task providers can extend the existing v1 table with `load_source`. If the full
model allocation cannot be made, the inference manager supplies a bounded,
seekable reader and keeps the model file open for the provider's lifetime.
The provider controls its weight cache and continues to use the same model
handle and lifecycle operations.

## Compiled native components

A native module can declare its built-in form in its existing `module.toml`:

```toml
[builtin]
package = "app_cc"
entry = "solar_os_cc_app_main"
```

The manifest owns the ID, name, version, lifecycle and exact library pins for
both deployment forms. The flavor generator selects descriptors after package,
target and capability resolution. The resulting registry is immutable; lookup
allocates no state. Manifest changes invalidate both CMake and PlatformIO
configuration. The core lifecycle manager uses this registry for compiled
resident components, with the same registration checks, leases and shutdown
as ELFs. Compiled components work without the optional ELF backend.
The compiler command also resolves its entry through this registry.
The optional `cc` group reads the canonical `cc` and `tinycc` manifests from
the sibling [solaros-tinycc](https://github.com/vulcanlogic/solaros-tinycc)
checkout. Set `SOLAROS_TINYCC_DIR` to use a different local checkout.
The compiler source is required when the group is enabled for ESP32-S3.

The built-in entry contract accepts lifecycle ABI 1 apps, jobs, drivers and
libraries. A foreground lifecycle ABI 2 app also names its compiled manifest
symbol in `[builtin].manifest`. That record uses the same validation, memory
admission, session ownership, input, suspend/resume and cleanup path as an ELF
foreground app. The package supplies both symbols. Compiled foreground entries
remain discoverable without an ELF backend or mounted storage. Existing firmware
apps without a native module manifest retain their application registry entries.

The public `components` service reports the compiled native descriptors. It
lists module identities, not service tables or attached hardware. Runtime state
is allocated only when a component's lifecycle starts. Compiled code stays in
firmware flash; external code occupies executable PSRAM while loaded.

### Shared component builder

SDK-only components declare their build beside their identity in `module.toml`:

```toml
[build]
entry = "main"
sources = ["main/app.c"]
include_dirs = ["main"]
archives = []
defines = { FEATURE_LEVEL = 1 }
```

Run `python3 scripts/build_native_component.py --manifest path/module.toml
--output build/component` to produce both a firmware archive and the manifest's
ELF artifact. `--mode builtin` or `--mode external` selects one output. The
default compiler follows the manifest's `target`. A module may list additional
supported MCUs in `targets`, selected with `--target esp32p4` or
`--target esp32s31` (for example, the `hello` module). ESP32 archives use
`--mode builtin`. The SDK builder creates target-specific ESP32-S3, ESP32-P4,
and ESP32-S31 ELF artifacts. External ELF loading supports ESP32-S3,
ESP32-P4 and ESP32-S31 firmware. Building external
output also requires a host C compiler for the OS ELF
validator. Sources, local includes and archives must stay within the module
directory. Archives may supply precompiled dependencies. C and freestanding
C++ sources are supported; automatic global constructors and destructors need
an explicit lifecycle and are rejected by this builder.

Both forms use the same compiled source objects, SDK headers, definitions,
archive dependencies and host import checks. Private definitions are localized;
only the entry and optional foreground manifest escape the firmware archive.
The external foreground manifest retains its fixed discovery name. External
libraries embed their declared SDK headers. The final packaged ELF passes the
same validator as the OS before outputs are published.

When `[builtin]` and `[build]` are both present, flavor resolution selects the
archive automatically. CMake and PlatformIO track the manifest, sources, local
headers, SDK and supplied archives. No firmware configuration header is visible
to the component, and the archive works without the ELF loader. Specialized
toolchain builds can continue to supply an archive separately, as the C compiler
does. The Hello app, job, driver and library manifests show standalone builds.

## System ABI

The C service contract is shared by firmware and native modules. Built-in
components can resolve known providers at link time. Native modules resolve
service tables through `get_service`. Each build exposes its available
providers through the same ABI. A module can declare required services in its
manifest. Language bindings belong to their interpreter packages.
See [Use the C SDK](manual/native-modules.md#use-the-c-sdk).

Public service declarations live in `api/native/definitions/` and their names,
versions and providers are registered in `api/native/services.toml`. Run
`python3 scripts/generate_native_api.py` after editing them. The generator
produces public headers, typed client helpers and provider dispatch code.
It groups helpers by service domain within the on-device SDK's 32 KiB per-file
limit. Consumers include `solar_os_native_client.h`.

Append optional methods to a service table and preserve the existing prefix.
Incompatible table or record changes require a new version. Keep ESP-IDF and
board details behind public records and handles. Document the owner and lifetime
of borrowed inputs, returned handles and retained callbacks in the service header.

The ABI lock records public declarations. The Xtensa layout baseline records
sizes, alignments and member offsets. Use `--update-lock` with the SDK generator
and `--update-baseline` with `scripts/check_native_layout.py` to record compatible
additions. Check them with the SDK generator's `--check` and the layout script.
Use `scripts/check_native_layout.py --target esp32p4` or `--target esp32s31`
to confirm that RISC-V GCC layouts still match the shared baseline.

`api/native/system.toml` maps Core declarations to public operations and names
reviewed private interfaces. For a review, export the declaration inventory with
`python3 scripts/audit_native_system.py --report inventory.json`. Its
`review_revision` values pin private interfaces to their declarations and local
types. Run `python3 scripts/audit_native_system.py --update-lock --require-full`
after completing a review. CI checks the lock and requires every declaration
to have a mapping or an explicit review.

## Service boundaries

Git, device flashing, and the model-zoo catalog/installer are application
implementations. Git is available as an installable native app from
`modules/git`. Their firmware backends live in `src/apps/` and belong to `app_git`,
`app_flash`, and `app_zoo`; selecting OS services does not select these apps.
They consume the shared transport, storage, crypto, and inference services.

Network ownership is intentionally split. `network.base`, `service.osc`, `job.osc`, `network.wireguard`, `network.mqtt`,
`network.ssh`, `network.mail`, `messaging.gateway`, `network.http-client`, and
`network.http-server` own their individual implementations. Image and document
decoding remain separate `media.image` and `media.document` packages.
Each flavor selects these services through its groups and the dependencies of
its applications. Target and board requirements still apply.

`service.osc` owns the bounded OSC 1.0 codec, incoming native-parameter
mapping, named volatile outbound bindings, and the `osc` shell command.
`job.osc` owns the IPv4 UDP socket, peer filtering, rate limit, source sampling,
and counters. It consumes the existing stream and control services.

`network.wireguard` depends on the generic network service and lwIP. It owns the
native tunnel, its bounded route table, persistent client profile, preferred
underlay changes, and light-sleep lifecycle. The network service owns the shared
lwIP route hook used by Wi-Fi, PPP, WireGuard, and other IP paths. WireGuard is
not part of either embedded scripting runtime.

`network.http-client` owns the shared TLS-enabled HTTP transport used by `curl`,
`webradio`, and `web`. It exposes request headers and bodies, redirects,
streaming response events, cross-task cancellation, per-I/O timeouts, and an
end-to-end deadline.
Callers continue to own their worker task and response consumer; see
[HTTP Client Service](https://github.com/nilseuropa/solar_os/blob/main/doc/http_client.md) for the native API and lifecycle.

`service.webradio` owns the disk-backed user station catalog on the current
storage root. `app.webradio`
combines that catalog with the shared HTTP client, MP3 codec, generic audio
output service, and `service.signal-widgets`. The signal-widget package owns
reusable signed-16-bit oscilloscope and DSP spectrum components; it depends on
`service.dsp`, whose eligible ESP32-S3 FFT path uses PIE SIMD. WebRadio requires
Wi-Fi but does not require the board-audio capability: a headless board can
include the app and later gain a default audio output from a runtime-attached
expansion. The foreground app owns separate network/decode and steady playback
workers joined by a PSRAM-preferred PCM jitter buffer. Suspending its UI leaves
those workers running; closing the app stops them and releases their resources.

`app.player` combines the shared audio and codec services with a persistent
playlist on the current storage root, the reusable storage browser, signal
widgets, and the reusable cassette widget. Its file browser selects existing
WAV/MP3 files. Player has no built-in-audio capability requirement, so a
runtime-attached output device can satisfy playback.

`app.recorder` is the interactive counterpart to `arecord`. It combines the
generic audio and stream services with the same storage browser, cassette,
oscilloscope, and spectrum packages as Player. It records PCM WAV from a
runtime-selected capture stream and does not require built-in board audio.
Its monitor transport loops the selected capture stream to the current default
output and visualization widgets without opening a recording file. Recorder
allocates its app-lifetime state in PSRAM on PSRAM boards and releases it when
the application closes. Its browser, widgets, conversion buffers, and PCM queue
also use PSRAM. Its 8 KiB capture/file worker and the reusable audio-player
sink are admitted as user-started foreground transports with internal stacks,
and continue while the Recorder UI is suspended. Capture and sink timing, plus
cache-disabled filesystem access, therefore do not depend on a PSRAM stack.
Recorder stores its selected input, destination folder, format, device gain,
volume, and visualizer under `.recorder` on the current storage root. Its
cassette animates only for record and playback; scope and spectrum continue to
present monitored input at the app's nominal 25 Hz graphical cadence.
Hardware input gain is exposed through an optional audio-device operation;
streams without a gain-capable owning device remain valid recording inputs and
show gain as unavailable.

`app.funcgen` combines `service.synth` with the shared oscilloscope widget.
It has no built-in-audio capability requirement and discovers runtime output
devices when opened. Its foreground and widget state prefer PSRAM; the bounded
oscillator state and Synth worker remain internal for deterministic rendering.
Every displayed control has a corresponding native parameter for physical and
MIDI control bindings.

The `agent` group selects `app.agent`; its `service.agent` dependency is added
automatically.
`service.agent` owns provider-neutral events, NVS-backed provider
configuration, bounded tool-loop policy, a declarative typed-tool registry,
and the OpenAI Responses/Chat-Completions adapter. The registry owns provider
schemas, output schemas, risk and availability metadata, and shared execution
for the system, storage, jobs, and policy-gated script tools. Its NVS-backed
`off`, `readonly`, `confirm`, and `all` policy filters advertised schemas and
is enforced again at execution time.
It depends on the shared HTTP and JSON services and is pruned from targets
without both Wi-Fi and PSRAM. Python and Lua are not dependencies. See
[Native Agent Service](manual/agent.md).

`app.python` and `app.lua` each depend on `service.script_runner`. That service
defines the common source/file request, bounded output, cancellation, deadline,
and completion-status contract. Each interpreter owns its language adapter and
single-owner guard. `app.agent` supplies installed adapters to both the manual
`agent script` command and the typed agent registry without making either
interpreter a dependency of the agent package.

Messaging is split into explicit layers: `service.messaging` owns
provider-neutral conversations, history, delivery state, and the pending
outbox; `messaging.gateway` owns gateway configuration and room commands;
`chat.transport.gateway` owns the gateway wire protocol; and
`job.gateway-sync` owns connection lifetime, retries, cursors, and gateway
delivery. The bounded store persists full messages on SD and uses the
Inbox's compact persistent records as its internal-flash fallback. Stable
producer IDs suppress transport replays before they reach either UI. `app.chat`
depends only on the provider-neutral Messaging service and is a foreground view
over that shared state; `job.chatd` remains the
independent local gateway server.

Inbox storage and presentation are also separate. Producers such as mail and
POCSAG depend only on `service.inbox`; it owns the bounded persistent ring under
`/.inbox/`, durable read state, producer-key replay suppression, and the
persisted opt-in notification-sound policy. Audio-capable builds enqueue the
sound through `service.audio`; Inbox remains available without audio hardware.
`app.inbox` adds the foreground browser and its shell command.

`service.synth` depends on the device-independent `service.audio` and provides
exclusive real-time PCM rendering for reusable synthesizers and emulated sound
hardware. It opens the default playback endpoint at runtime, so firmware
without built-in board audio can use a subsequently attached output expansion.
The selected audio provider retains hardware-codec, global-volume, and
output-serialization ownership; the synth service owns a bounded render block,
dedicated worker, client ownership, and deadline/error counters. Native apps
can supply an independent signed 16-bit stereo render callback.

USB host input and storage are provided by `service.usb-host` and
`service.usb-storage`. The storage service depends on the host service.
`service.hid` provides USB HID peripheral output on supported targets.
