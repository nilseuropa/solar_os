#!/usr/bin/env python3
"""Character-by-character Telnet echo test for the buffered driver.

Run the same script against the old and C+ firmware. The old build must fail
at the first echo check; C+ must pass each step before Enter is sent.
"""
from __future__ import annotations

import argparse
import json
import socket
import time
from pathlib import Path

CLIENT = Path(__file__).resolve().parents[2] / "dist/port_flush_validation/telnet_probe_client.py"
if not CLIENT.is_file():
    CLIENT = Path(__file__).resolve().with_name("telnet_probe_client.py")
import importlib.util
spec = importlib.util.spec_from_file_location("telnet_probe_client", CLIENT)
if spec is None or spec.loader is None:
    raise SystemExit(f"cannot load {CLIENT}")
client_mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(client_mod)


def read_for(client, seconds: float) -> bytes:
    before = len(client.data)
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        try:
            chunk = client.sock.recv(4096)
        except socket.timeout:
            continue
        except OSError:
            break
        if not chunk:
            time.sleep(0.01)
            continue
        client.m.bytes_rx += len(chunk)
        client.raw.extend(chunk)
        client.feed(chunk)
        client.answer_probes()
    return bytes(client.data[before:])


def step(result: list[dict], name: str, ok: bool, detail: str = "") -> bool:
    result.append({"step": name, "ok": ok, "detail": detail})
    print(f"{'PASS' if ok else 'FAIL'} {name} {detail}")
    return ok


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", required=True)
    parser.add_argument("--port", type=int, default=23)
    parser.add_argument("--ttype", choices=("xterm", "vt100", "dumb"), default="xterm")
    parser.add_argument("--json-out", default="")
    args = parser.parse_args()

    result: list[dict] = []
    client = client_mod.TelnetProbeClient(args.host, args.port, args.ttype, 8.0)
    try:
        if not client.read_until(time.monotonic() + 8.0, 1):
            step(result, "prompt", False, "no initial prompt")
            return 1
        step(result, "prompt", True)

        client.send(b"a")
        echo = read_for(client, 0.5)
        if not step(result, "single-char-echo-before-enter", b"a" in echo,
                    f"received={echo!r}"):
            return 1

        client.send(b"bc")
        echo = read_for(client, 0.5)
        if not step(result, "multi-char-echo", b"bc" in echo,
                    f"received={echo!r}"):
            return 1

        client.send(b"\x7f")
        output = read_for(client, 0.5)
        ok = (b"\b" in output) if args.ttype == "dumb" else (b"\x1b[" in output or b"\b" in output)
        if not step(result, "backspace-before-enter", ok, f"received={output!r}"):
            return 1

        client.send(b"\x1b[D")
        output = read_for(client, 0.5)
        if args.ttype == "dumb":
            step(result, "cursor-left-unsupported", True, "skipped for DUMB")
        elif not step(result, "cursor-left", b"\x1b[" in output, f"received={output!r}"):
            return 1

        client.send(b"\r")
        if not client.read_until(time.monotonic() + 3.0, 2):
            step(result, "command-prompt", False, "no prompt after Enter")
            return 1
        step(result, "command-prompt", True)

        client.send(b"\x1b[A")
        output = read_for(client, 0.5)
        if not step(result, "history-echo", b"bc" in output or b"help" in output,
                    f"received={output!r}"):
            return 1

        client.send(b"\x1b[B")
        read_for(client, 0.3)
        client.send(b"he\t")
        output = read_for(client, 0.8)
        if not step(result, "autocomplete-output", len(output) > 0,
                    f"received={output!r}"):
            return 1

        client.send(b"\r")
        if not client.read_until(time.monotonic() + 3.0, 3):
            step(result, "autocomplete-prompt", False, "no prompt")
            return 1
        step(result, "autocomplete-prompt", True)
    finally:
        client.close()

    if args.json_out:
        Path(args.json_out).write_text(json.dumps(result, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
