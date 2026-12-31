# SolarOS native hello module

This is the minimal official native module used to exercise the SolarOS module
build, publication, installation, and `load` paths. It imports only the
versioned `solar_os_native_host_v1` function table.

Build it with an ESP-IDF 6.1 environment:

```sh
idf.py set-target esp32s3
idf.py build
```

The module is written to `build/solaros_native_hello.app.elf`. The same sources
can be built with the SDK-only component builder for ESP32-S3, ESP32-P4 or ESP32-S31:

```sh
python3 scripts/build_native_component.py --manifest modules/examples/hello/module.toml \
    --target esp32p4 --mode external --output /tmp/hello-p4
```

Run the command from the SolarOS checkout with the RISC-V GCC toolchain installed. Use `--target esp32s31` for S31.
A manually copied artifact for the matching MCU can be run directly:

```text
load solaros_native_hello.app.elf SolarOS
```

After publication through `solar_os_cid`, install and run it with:

```text
pkg available
pkg install hello
hello SolarOS
```

The expected output is `Hello from a SolarOS native module, SolarOS!`. Installed
application modules are resolved as `/modules/apps/<command>.elf`; built-in
commands, compiled applications, and aliases take precedence. The initial
runtime unloads the module as soon as `main` returns, so this example does not
create tasks or retain callbacks. Use `load /modules/apps/hello.elf SolarOS` to
exercise the low-level loader directly.
