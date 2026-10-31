# SolarOS development: PlatformIO (pioarduino ESP-IDF platform), host test
# toolchain, and the libraries SolarOS's QEMU builds against. Multi-arch
# (amd64 and arm64).
FROM mcr.microsoft.com/devcontainers/python:3.12-bookworm

ARG PLATFORMIO_VERSION=6.2.0
ARG ESPTOOL_VERSION=5.6.0

# Host tests compile C/C++ with cc/c++ and cmake. `pio run -t qemu` builds
# SolarOS's QEMU on first use (scripts/solaros_qemu_build.py) and finds
# glib, pixman, SDL2, slirp and gcrypt through pkg-config.
# cc/c++ is a wrapper (see cc-wrapper): GCC, except AddressSanitizer builds
# use clang 14, the only ASan here that starts on arm64 kernels with 39-bit
# virtual addresses (GCC 12/14 and clang 15+ assume 48-bit). Firmware builds
# use Espressif's own toolchains, unaffected.
RUN apt-get update && export DEBIAN_FRONTEND=noninteractive \
    && apt-get install -y --no-install-recommends \
        build-essential clang libclang-rt-14-dev liblz4-1 cmake ninja-build git curl xz-utils \
        libusb-1.0-0 udev \
        pkg-config libglib2.0-dev libpixman-1-dev libsdl2-dev libslirp-dev libgcrypt20-dev \
    && rm -rf /var/lib/apt/lists/*
COPY strl.c /tmp/strl.c
RUN gcc -O2 -fPIC -c /tmp/strl.c -o /tmp/strl.o \
    && ar rcs /usr/local/lib/libstrl.a /tmp/strl.o && rm /tmp/strl.*
COPY --chmod=0755 cc-wrapper /usr/local/bin/cc
RUN ln -s cc /usr/local/bin/c++

# PlatformIO Core and the Python modules the build scripts and tests import.
RUN pip install --no-cache-dir \
        "platformio==${PLATFORMIO_VERSION}" \
        "esptool==${ESPTOOL_VERSION}" \
        pyserial pillow cryptography lz4

# ~/.platformio (toolchains, ESP-IDF, the built QEMU) is a named volume
# (devcontainer.json) so it survives rebuilds. A new volume copies the
# ownership of the directory it mounts over, so create it as vscode.
USER vscode
RUN mkdir -p /home/vscode/.platformio
