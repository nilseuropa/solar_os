"""Managed Espressif QEMU installation, virtual flash, and launch arguments."""

from __future__ import annotations

import hashlib
from contextlib import ExitStack
import json
import os
from pathlib import Path
import subprocess
import sys


FLASH_BYTES = 16 * 1024 * 1024
QEMU_GRAPHICAL_BOARDS = ("qemu_esp32s3_rgb", "qemu_esp32s3_mono", "qemu_esp32s3_mono_120x32")
QEMU_BOARDS = ("qemu_esp32s3", *QEMU_GRAPHICAL_BOARDS)
DEFAULT_UART0_MODE = "stdio" if sys.platform == "win32" else "pty"
# QMP control socket, created in the build directory QEMU runs in.
QMP_SOCKET = "qmp"


def prepare_host_storage(project: Path, configured: str) -> Path | None:
    if configured.strip().lower() in ("none", "off", ""):
        return None
    directory = Path(configured).expanduser()
    if not directory.is_absolute(): directory = project / directory
    directory.mkdir(parents=True, exist_ok=True)
    return directory.resolve()


def prepare_audio_backend(project: Path, configured: str) -> str:
    if configured in ("sdl", "none", "off"):
        return configured
    if configured.startswith("wav:") and configured[4:]:
        path = Path(configured[4:]).expanduser()
        if not path.is_absolute(): path = project / path
        path.parent.mkdir(parents=True, exist_ok=True)
        return "wav:" + str(path.resolve())
    raise ValueError("QEMU audio must be 'sdl', 'none', 'off', or 'wav:/path/to/output.wav'")


def ensure_qemu(package: Path, framework: Path) -> Path:
    manifest = package / "tools.json"
    tool = json.loads(manifest.read_text())["tools"][0]
    version = next(v["name"] for v in tool["versions"] if v["status"] == "recommended")
    cache = package / "cache"
    executable = cache / "tools" / tool["name"] / version / "qemu" / "bin" / (
        "qemu-system-xtensa.exe" if os.name == "nt" else "qemu-system-xtensa")
    if not executable.is_file():
        print(f"Installing Espressif QEMU {version} in PlatformIO's tool cache", flush=True)
        subprocess.run([
            sys.executable, str(framework / "tools" / "idf_tools.py"),
            "--non-interactive", "--tools-json", str(manifest), "install", tool["name"],
        ], env=dict(os.environ, IDF_TOOLS_PATH=str(cache), IDF_PATH=str(framework)), check=True)
    if not executable.is_file():
        raise RuntimeError(f"QEMU installation did not produce {executable}")
    return executable


def prepare_flash(build: Path, images: list[tuple[int, Path]]) -> Path:
    """Reuse guest-written flash until the build's flash inputs change."""
    digest = hashlib.sha256()
    previous_end = 0
    for offset, path in sorted(images):
        data = path.read_bytes()
        if offset < previous_end or offset + len(data) > FLASH_BYTES:
            raise ValueError(f"Invalid or overlapping QEMU flash image: {path} at {offset:#x}")
        digest.update(f"{offset}:{len(data)}:".encode())
        digest.update(data)
        previous_end = offset + len(data)

    image = build / "flash_image.bin"
    stamp = build / "flash_image.sha256"
    fingerprint = digest.hexdigest()
    if (image.is_file() and image.stat().st_size == FLASH_BYTES and
            stamp.is_file() and stamp.read_text().strip() == fingerprint):
        return image

    temporary = image.with_suffix(".bin.tmp")
    with temporary.open("wb") as output:
        erased = b"\xff" * (64 * 1024)
        for _ in range(FLASH_BYTES // len(erased)):
            output.write(erased)
        for offset, path in images:
            output.seek(offset)
            output.write(path.read_bytes())
    temporary.replace(image)
    stamp.write_text(fingerprint + "\n")
    print(f"Prepared fresh virtual flash: {image}", flush=True)
    return image


def prepare_uart0(build: Path, mode: str) -> None:
    """Remove only a broken link left by an earlier emulator crash."""
    if mode != "pty":
        return
    port = build / "uart0"
    if port.is_symlink() and not port.exists():
        port.unlink()
    if port.exists() or port.is_symlink():
        raise RuntimeError(f"UART0 path already exists: {port}; stop the other emulator first")


def qemu_environment(display: str = "window") -> dict[str, str]:
    """The emulator's environment for a visible or a hidden display window."""
    if display not in ("window", "hidden"):
        raise ValueError("QEMU display must be 'window' or 'hidden'")
    environment = dict(os.environ)
    if display == "hidden":
        # The virtual panel reaches the host only when a display backend
        # refreshes it, and the guest waits for that. SDL's dummy video driver
        # keeps the refresh running without opening a window.
        environment["SDL_VIDEODRIVER"] = "dummy"
    return environment


def launch_qemu(command: list[str], build: Path, environment: dict[str, str] | None = None) -> int:
    # PlatformIO filters SCons output through line-buffered build pipes. QEMU's
    # interactive monitor/stdio console must use the real terminal directly.
    if not sys.stdin.isatty() or "-qmp" in command:
        return subprocess.call(command, cwd=build, env=environment)
    with ExitStack() as stack:
        if sys.platform == "win32":
            incoming = stack.enter_context(open("CONIN$", "rb", buffering=0))
            outgoing = stack.enter_context(open("CONOUT$", "wb", buffering=0))
        else:
            incoming = outgoing = stack.enter_context(open("/dev/tty", "r+b", buffering=0))
        return subprocess.call(command, cwd=build, stdin=incoming, stdout=outgoing, stderr=outgoing,
                               env=environment)


def qemu_command(executable: Path, board: str, image: Path,
                 pointer_mode: str = "touch", uart0_mode: str = DEFAULT_UART0_MODE,
                 storage: Path | None = None, audio: str = "off", zoom: int = 2,
                 control: bool = False) -> list[str]:
    if board not in QEMU_BOARDS:
        raise ValueError(f"Not a QEMU board: {board}")
    graphical = board in QEMU_GRAPHICAL_BOARDS
    if isinstance(zoom, bool) or not isinstance(zoom, int) or not 1 <= zoom <= 4:
        raise ValueError("QEMU window zoom must be an integer from 1 to 4")
    if pointer_mode not in ("touch", "mouse"):
        raise ValueError("QEMU pointer mode must be 'touch' or 'mouse'")
    if uart0_mode not in ("pty", "stdio"):
        raise ValueError("QEMU UART0 mode must be 'pty' or 'stdio'")
    if uart0_mode == "pty" and sys.platform == "win32":
        raise ValueError("QEMU virtual serial ports require Linux/macOS or WSL; use stdio on native Windows")
    # QEMU's option parser escapes literal commas by doubling them.
    flash = str(image).replace(",", ",,")
    log = str(image.parent / "uart0.log").replace(",", ",,")
    command = [
        str(executable), "-machine", "esp32s3", "-m", "8M",
        "-global", "driver=ssi_psram,property=is_octal,value=true",
        "-drive", f"file={flash},if=mtd,format=raw",
        "-display", f"sdl,zoom={zoom}" if graphical else "none",
    ]
    if uart0_mode == "pty":
        port = str(image.parent / "uart0").replace(",", ",,")
        command += ["-chardev", f"pty,id=uart0,path={port},logfile={log}",
                    "-serial", "chardev:uart0"]
        # A control socket is for programs; it takes the place of the
        # terminal monitor so the emulator needs no terminal at all.
        command += ["-monitor", "none" if control else "stdio"]
    else:
        command += ["-monitor", "none",
                    "-chardev", f"stdio,id=console,mux=on,signal=off,logfile={log}",
                    "-serial", "chardev:console", "-mon", "chardev=console,mode=readline"]
    if control:
        # A Unix socket path holds at most 107 bytes on Linux (103 on macOS),
        # which a nested checkout's build directory can exceed. launch_qemu
        # runs QEMU in the build directory, so the bare name always fits.
        command += ["-qmp", f"unix:{QMP_SOCKET},server=on,wait=off"]
    if graphical:
        command += ["-global", "solar-os-input.absolute=" + ("on" if pointer_mode == "touch" else "off"),
                    "-nic", "user,model=open_eth"]
    else:
        command += ["-nic", "none"]
    if storage is not None:
        command += ["-global", "solar-os-hostfs.root=" + str(storage).replace(",", ",,")]
    if audio != "off":
        if audio in ("sdl", "none"):
            backend = audio
        elif audio.startswith("wav:") and audio[4:]:
            backend = "wav"
        else:
            raise ValueError("QEMU audio must be 'sdl', 'none', 'off', or 'wav:/path/to/output.wav'")
        options = f"{backend},id=solaros-audio,out.frequency=48000,out.channels=2,out.format=s16"
        if backend == "wav": options += ",path=" + audio[4:].replace(",", ",,")
        command += ["-audiodev", options, "-global", "solar-os-audio.audiodev=solaros-audio"]
    return command
