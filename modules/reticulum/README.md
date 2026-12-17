# Reticulum native library

The ESP32-S3 library contains microReticulum, the TCP and LoRa transports,
and the LXMF provider. The firmware provides the `reticulum` command and a
background job that holds a library lease until its worker returns. After
installation, use **Messages → Add instance → LXMF (Reticulum)** to create an
identity. In **Connections**, choose **Start worker** to configure the transport.
Messages and the job both restore saved LXMF instances when loading the provider.

```text
pkg install reticulum
job start reticulum HOST 4242
reticulum status
job stop reticulum
pkg unload reticulum
```

The job supports a packet radio and an explicit LoRa profile as well. See the
[Reticulum manual](../../doc/manual/reticulum.md) for radio, identity and LXMF
commands. Unloading closes Messaging registrations before releasing the ELF.
Saved identities, profiles and messaging history stay on storage.

## Build

```sh
python3 modules/reticulum/build.py --environment thinknode_m9
```

The builder configures an ESP32-S3 SDK and emits
`.pio/modules/reticulum/reticulum.library.elf`. `--sdk-build-dir` reuses an
existing SDK build with `compile_commands.json`. The firmware and library use
the same SDK, and the library checks the controller's ABI and SDK layout when
it first opens. The library links a private C++ runtime, following ESP-DL's
constructor, exception-frame and finalizer setup. It uses firmware services
for hardware, storage and messaging. The builder checks relocations and
imports in the packaged ELF.
