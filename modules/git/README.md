# Git for SolarOS

Install Git with `pkg install git` on compatible boards with PSRAM and the
required filesystem and networking services. The same libgit2 engine and
commands are available in custom firmware with the `git` group enabled.

Run `git help` for command syntax. See the [Git manual](../../doc/manual/git.md)
for local repositories, SSH authentication, HTTPS clones and supported workflows.
Repositories use the standard desktop Git format.

## Build

With the target GCC toolchain on PATH, build from the SolarOS checkout.
The default is ESP32-S3; add `-DIDF_TARGET=esp32p4` or
`-DIDF_TARGET=esp32s31` for RISC-V.

```sh
cmake -S modules/git -B build/git
cmake --build build/git --target elf
```

The pinned libgit2 source and SHA-256 are shared with the firmware component.
Pass `-DSOLAROS_GIT_SOURCE_DIR=/path/to/pinned/libgit2` to reuse an existing
source checkout. The build produces and validates `git.app.elf` using the
versioned SolarOS SDK. The ELF contains libgit2 and its bundled dependencies;
file handles, SSH and certificate-verified TLS are provided by the host.

See the [component notes](../../components/solaros_git/README.md) for source
adaptations, licensing and host interoperability tests.
