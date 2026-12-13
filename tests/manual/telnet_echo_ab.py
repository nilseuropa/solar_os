#!/usr/bin/env python3
"""Character echo A/B test for the buffered Telnet driver.

The old firmware must fail the first echo check. The C+ firmware must pass
each step before Enter is sent. Results and raw transcript are always saved.
"""
from __future__ import annotations

import argparse
import importlib.util
import json
import socket
import time
from pathlib import Path

HERE = Path(__file__).resolve()
CLIENT = HERE.with_name("telnet_probe_client.py")
if not CLIENT.is_file():
    CLIENT = HERE.parents[2] / "dist/port_flush_validation/telnet_probe_client.py"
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


def wait_prompt(client, target: int, timeout: float = 3.0) -> bool:
    return client.read_until(time.monotonic() + timeout, target)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", required=True)
    parser.add_argument("--port", type=int, default=2323)
    parser.add_argument("--ttype", choices=("xterm", "vt100", "dumb"), default="xterm")
    parser.add_argument("--json-out", default="")
    parser.add_argument("--transcript-out", default="")
    args = parser.parse_args()

    steps: list[dict] = []
    success = True
    client = None
    transcript = ""
    try:
        client = client_mod.TelnetProbeClient(args.host, args.port, args.ttype, 8.0)
        if not wait_prompt(client, 1, 8.0):
            raise RuntimeError("no initial prompt")
        steps.append({"step": "prompt", "ok": True})

        client.send(b"a")
        received = read_for(client, 0.5)
        if b"a" not in received:
            raise RuntimeError(f"single-char echo missing: {received!r}")
        steps.append({"step": "single-char-echo-before-enter", "ok": True})

        client.send(b"bc")
        received = read_for(client, 0.5)
        if b"bc" not in received:
            raise RuntimeError(f"multi-char echo missing: {received!r}")
        steps.append({"step": "multi-char-echo-before-enter", "ok": True})

        client.send(b"\x7f")
        received = read_for(client, 0.5)
        if args.ttype == "dumb":
            if b"\b" not in received:
                raise RuntimeError(f"DUMB backspace missing: {received!r}")
        elif b"\x1b[" not in received and b"\b" not in received:
            raise RuntimeError(f"VT100 backspace redraw missing: {received!r}")
        steps.append({"step": "backspace-before-enter", "ok": True})

        client.send(b"\x1b[D")
        received = read_for(client, 0.5)
        if args.ttype == "dumb":
            steps.append({"step": "cursor-left-skipped-dumb", "ok": True})
        elif b"\x1b[" not in received:
            raise RuntimeError(f"cursor-left redraw missing: {received!r}")
        else:
            steps.append({"step": "cursor-left-before-enter", "ok": True})

        # Finish the edited line, then use a non-interactive command with a
        # known output for history and autocomplete.
        client.send(b"\r")
        if not wait_prompt(client, 2):
            raise RuntimeError("no prompt after clearing the edited line")
        steps.append({"step": "edited-line-prompt", "ok": True})

        client.send(b"echo hist-ok\r")
        if not wait_prompt(client, 3):
            raise RuntimeError("no prompt after echo hist-ok")
        steps.append({"step": "echo-command", "ok": True})

        client.send(b"\x1b[A")
        received = read_for(client, 0.6)
        if b"echo hist-ok" not in received:
            raise RuntimeError(f"history did not restore echo hist-ok: {received!r}")
        steps.append({"step": "history-restore-before-enter", "ok": True})

        client.send(b"\r")
        if not wait_prompt(client, 4):
            raise RuntimeError("no prompt after history command")
        steps.append({"step": "history-command-prompt", "ok": True})

        client.send(b"ech")
        client.send(b"\t")
        received = read_for(client, 0.8)
        if b"echo" not in received:
            raise RuntimeError(f"autocomplete did not emit echo: {received!r}")
        client.send(b" autocomplete-ok\r")
        received = read_for(client, 0.8)
        if b"autocomplete-ok" not in received:
            raise RuntimeError(f"autocomplete output missing: {received!r}")
        if not wait_prompt(client, 5):
            raise RuntimeError("no prompt after autocomplete command")
        steps.append({"step": "autocomplete-echo-and-output", "ok": True})
    except Exception as exc:  # noqa: BLE001 - preserve diagnostics
        success = False
        steps.append({"step": "failure", "ok": False, "detail": str(exc)})
    finally:
        if client is not None:
            transcript = bytes(client.raw).decode("utf-8", "replace")
            transcript += "\n--- parsed ---\n" + bytes(client.data).decode("utf-8", "replace")
            client.close()

    for item in steps:
        print(("PASS " if item["ok"] else "FAIL ") + item["step"] +
              (f" {item['detail']}" if item.get("detail") else ""))

    if args.json_out:
        Path(args.json_out).write_text(json.dumps(
            {"success": success, "steps": steps}, indent=2))
    if args.transcript_out:
        Path(args.transcript_out).write_text(transcript)
    return 0 if success else 1


if __name__ == "__main__":
    raise SystemExit(main())
