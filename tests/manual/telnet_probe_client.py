#!/usr/bin/env python3
"""Exercise SolarOS Telnetd with a truly buffered ANSI probe client.

The client negotiates TTYPE/NAWS normally, answers DA (ESC[c) and DSR
(ESC[6n) requests, sends a shell command, and optionally reconnects.

Expected server-side experiment instrumentation is prefixed TELNET-EXP.
"""
from __future__ import annotations

import argparse
import json
import re
import socket
import time
from dataclasses import dataclass, field
from typing import Optional

IAC = 255
DONT, DO, WONT, WILL = 254, 253, 252, 251
SB, SE = 250, 240
OPT_ECHO, OPT_SGA, OPT_TTYPE, OPT_NAWS, OPT_LINEMODE = 1, 3, 24, 31, 34
TTYPE_IS, TTYPE_SEND = 0, 1

DA_REQUEST = b"\x1b[c"
DSR_REQUEST = b"\x1b[6n"
DA_REPLY = b"\x1b[?1;2c"
DSR_REPLY = b"\x1b[24;80R"
PROMPT_RE = re.compile(rb"[^\r\n]{0,80}:/[^\r\n]{0,80} ")


@dataclass
class Metrics:
    run: int = 0
    ttype: str = ""
    connected: bool = False
    bytes_rx: int = 0
    bytes_tx: int = 0
    da_received: int = 0
    dsr_received: int = 0
    da_replies: int = 0
    dsr_replies: int = 0
    prompts: int = 0
    prompt_seen: bool = False
    command_sent: bool = False
    command_prompt_seen: bool = False
    expectation: str = ""
    expected_profile: str = ""
    expected_requested_profile: str = ""
    observed_profile: str = "ambiguous"
    server_profile: str = ""
    server_requested_profile: str = ""
    profile_confirmed: bool = False
    requested_profile_confirmed: bool = False
    success: bool = False
    failures: list[str] = field(default_factory=list)
    telnet_will: int = 0
    telnet_do: int = 0
    ttype_sent: bool = False
    naws_sent: bool = False
    elapsed_s: float = 0.0
    error: str = ""
    text: str = ""
    raw_text: str = ""
    raw_hex: str = ""
    events: list[str] = field(default_factory=list)


class TelnetProbeClient:
    def __init__(self, host: str, port: int, ttype: str, timeout: float):
        self.sock = socket.create_connection((host, port), timeout=5.0)
        try:
            self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        except OSError:
            pass
        self.sock.settimeout(0.1)
        self.ttype = ttype
        self.timeout = timeout
        self.m = Metrics(ttype=ttype)
        self.iac = False
        self.verb: Optional[int] = None
        self.sb = False
        self.sb_opt: Optional[int] = None
        self.sb_data = bytearray()
        self.raw = bytearray()
        self.data = bytearray()
        self.replied = set()
        self.start = time.monotonic()
        self.announce_ttype_early()

    def announce_ttype_early(self) -> None:
        # SolarOS Telnetd selects the shell profile after a 200 ms prime
        # window.  Announce and provide TTYPE immediately so the value is
        # already parsed before that selection, independent of TCP Nagle.
        self.send(bytes((IAC, WILL, OPT_TTYPE)))
        self.send_sb(OPT_TTYPE, bytes((TTYPE_IS,)) + self.ttype.encode("ascii", "replace"))
        self.m.ttype_sent = True
        self.m.events.append(f"early TTYPE {self.ttype}")

    def send(self, payload: bytes) -> None:
        self.sock.sendall(payload)
        self.m.bytes_tx += len(payload)

    def send_cmd(self, verb: int, opt: int) -> None:
        self.send(bytes((IAC, verb, opt)))

    def send_sb(self, opt: int, payload: bytes) -> None:
        self.send(bytes((IAC, SB, opt)) + payload + bytes((IAC, SE)))

    def reply_negotiation(self, verb: int, opt: int) -> None:
        key = (verb, opt)
        if key in self.replied:
            return
        self.replied.add(key)
        if verb == WILL:
            self.m.telnet_will += 1
            self.send_cmd(DO, opt)
        elif verb == DO:
            self.m.telnet_do += 1
            self.send_cmd(WILL, opt)
            if opt == OPT_TTYPE:
                self.m.events.append("WILL TTYPE")
            elif opt == OPT_NAWS:
                # Deliberately advertise dimensions; the experiment must
                # ignore NAWS and use the ANSI size response instead.
                self.send_sb(OPT_NAWS, bytes((0, 120, 0, 40)))
                self.m.naws_sent = True
                self.m.events.append("NAWS 120x40")
            elif opt == OPT_SGA:
                self.m.events.append("WILL SGA")
        elif verb == DONT:
            self.send_cmd(WONT, opt)
        elif verb == WONT:
            self.send_cmd(DONT, opt)

    def handle_sb(self) -> None:
        if self.sb_opt == OPT_TTYPE and len(self.sb_data) >= 1 and self.sb_data[0] == TTYPE_SEND:
            self.send_sb(OPT_TTYPE, bytes((TTYPE_IS,)) + self.ttype.encode("ascii", "replace"))
            self.m.ttype_sent = True
            self.m.events.append(f"TTYPE IS {self.ttype}")
        self.sb_data.clear()

    def feed(self, chunk: bytes) -> None:
        for byte in chunk:
            if self.sb:
                if self.iac:
                    self.iac = False
                    if byte == SE:
                        self.sb = False
                        self.handle_sb()
                    elif byte == IAC:
                        self.sb_data.append(IAC)
                    else:
                        self.sb = False
                elif byte == IAC:
                    self.iac = True
                elif self.sb_opt is None:
                    self.sb_opt = byte
                else:
                    self.sb_data.append(byte)
                continue
            if self.iac:
                self.iac = False
                if byte == IAC:
                    self.data.append(IAC)
                elif byte in (WILL, WONT, DO, DONT):
                    self.verb = byte
                elif byte == SB:
                    self.sb = True
                    self.sb_opt = None
                    self.sb_data.clear()
                continue
            if self.verb is not None:
                self.reply_negotiation(self.verb, byte)
                self.verb = None
            elif byte == IAC:
                self.iac = True
            else:
                self.data.append(byte)

    def answer_probes(self) -> None:
        current = bytes(self.data)
        da = current.count(DA_REQUEST)
        dsr = current.count(DSR_REQUEST)
        while self.m.da_replies < da:
            self.send(DA_REPLY)
            self.m.da_replies += 1
            self.m.events.append("DA reply")
        while self.m.dsr_replies < dsr:
            self.send(DSR_REPLY)
            self.m.dsr_replies += 1
            self.m.events.append("DSR reply")
        self.m.da_received = da
        self.m.dsr_received = dsr

    def prompt_count(self) -> int:
        return len(PROMPT_RE.findall(bytes(self.data)))

    def read_until(self, deadline: float, prompt_target: Optional[int]) -> bool:
        if prompt_target is not None and self.prompt_count() >= prompt_target:
            self.m.prompts = self.prompt_count()
            self.m.prompt_seen = self.m.prompts >= 1
            self.m.command_prompt_seen = self.m.prompts >= 2
            return True
        while time.monotonic() < deadline:
            try:
                chunk = self.sock.recv(4096)
            except socket.timeout:
                chunk = b""
            except OSError as exc:
                self.m.error = str(exc)
                return False
            if chunk:
                self.m.bytes_rx += len(chunk)
                self.raw.extend(chunk)
                self.feed(chunk)
                self.answer_probes()
                prompts = self.prompt_count()
                if prompts > self.m.prompts:
                    self.m.prompts = prompts
                    self.m.prompt_seen = prompts >= 1
                    self.m.command_prompt_seen = prompts >= 2
                    self.m.events.append(f"prompt {prompts}")
                if prompt_target is not None and prompts >= prompt_target:
                    return True
            else:
                time.sleep(0.02)
        return False

    def run(self, command: Optional[str], run_number: int) -> Metrics:
        self.m.run = run_number
        self.m.connected = True
        first_prompt = self.read_until(time.monotonic() + self.timeout, 1)
        if first_prompt and command:
            self.send(command.encode("utf-8") + b"\r\n")
            self.m.command_sent = True
            self.read_until(time.monotonic() + min(self.timeout, 3.0), 2)
        self.m.elapsed_s = round(time.monotonic() - self.start, 3)
        self.m.text = bytes(self.data).decode("utf-8", "replace")
        self.m.raw_text = bytes(self.raw).decode("utf-8", "replace")
        self.m.raw_hex = bytes(self.raw).hex()
        return self.m

    def close(self) -> None:
        try:
            self.sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.sock.close()


def requested_profile(ttype: str) -> str:
    if ttype in ("xterm", "ansi"):
        return "auto"
    if ttype == "vt100":
        return "vt100"
    return "dumb"


def expected_selected_profile(ttype: str, expect: str) -> str:
    if ttype in ("xterm", "ansi"):
        return "vt100" if expect == "final" else "dumb"
    if ttype == "vt100":
        return "vt100"
    return "dumb"


def infer_observed_profile(metrics: Metrics) -> str:
    # DA and DSR can only be delivered when the selected profile is VT100.
    if metrics.da_received or metrics.dsr_received:
        return "vt100"
    if metrics.prompt_seen:
        return "dumb"
    return "ambiguous"


def expected_failures(metrics: Metrics, ttype: str, expect: str,
                      server_profile: str = "",
                      server_requested: str = "") -> list[str]:
    failures: list[str] = []
    if not metrics.connected:
        failures.append("not connected")
    if metrics.error:
        failures.append(f"socket error: {metrics.error}")

    expected_selected = expected_selected_profile(ttype, expect)
    expected_requested = requested_profile(ttype)
    observed = infer_observed_profile(metrics)
    metrics.expected_profile = expected_selected
    metrics.expected_requested_profile = expected_requested
    metrics.observed_profile = observed
    metrics.server_profile = server_profile
    metrics.server_requested_profile = server_requested

    if server_profile:
        metrics.profile_confirmed = server_profile != "unknown"
        if metrics.profile_confirmed and server_profile != expected_selected:
            failures.append(
                f"selected server profile {server_profile} does not match expected {expected_selected}")
        if not metrics.profile_confirmed:
            failures.append("server profile not confirmed")
    else:
        metrics.profile_confirmed = observed != "ambiguous"
        if metrics.profile_confirmed and observed != expected_selected:
            failures.append(
                f"observed selected profile {observed} does not match expected {expected_selected}")
        if not metrics.profile_confirmed:
            failures.append("server profile not confirmed; pass --server-profile from TELNET-EXP terminal profile log")

    if server_requested:
        metrics.requested_profile_confirmed = server_requested != "unknown"
        if metrics.requested_profile_confirmed and server_requested != expected_requested:
            failures.append(
                f"server requested profile {server_requested} does not match TTYPE expectation {expected_requested}")
        if not metrics.requested_profile_confirmed:
            failures.append("requested server profile not confirmed")
    else:
        metrics.requested_profile_confirmed = False

    if expect == "final":
        if ttype in ("xterm", "ansi"):
            if metrics.da_received < 1:
                failures.append("DA request not received")
            if metrics.da_replies < 1:
                failures.append("DA reply not sent")
            if metrics.dsr_received < 1:
                failures.append("DSR request not received")
            if metrics.dsr_replies < 1:
                failures.append("DSR reply not sent")
        elif ttype == "vt100":
            if metrics.da_received != 0:
                failures.append("DA unexpectedly received in vt100 mode")
            if metrics.dsr_received < 1:
                failures.append("DSR request not received")
            if metrics.dsr_replies < 1:
                failures.append("DSR reply not sent")
        else:
            if metrics.da_received or metrics.dsr_received:
                failures.append("ANSI probes unexpectedly received in dumb mode")
        if not metrics.prompt_seen:
            failures.append("initial prompt not delivered")
        if metrics.command_sent and not metrics.command_prompt_seen:
            failures.append("prompt after command not delivered")
    else:
        if metrics.prompt_seen:
            failures.append("old build unexpectedly delivered a prompt")
        if metrics.da_received or metrics.dsr_received:
            failures.append("old build unexpectedly delivered an ANSI request")
    return failures


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", required=True)
    parser.add_argument("--port", type=int, default=23)
    parser.add_argument("--ttype", default="xterm", choices=("xterm", "vt100", "dumb", "ansi"))
    parser.add_argument("--command", default="help")
    parser.add_argument("--runs", type=int, default=1)
    parser.add_argument("--expect", choices=("final", "old"), default="final",
                        help="expected observation: final functionality or old-bug reproduction")
    parser.add_argument("--server-profile", choices=("vt100", "ansi", "dumb", "unknown"),
                        default="", help="selected profile from the TELNET-EXP 'terminal profile' log")
    parser.add_argument("--server-requested", choices=("auto", "vt100", "ansi", "dumb", "unknown"),
                        default="", help="requested profile from the TELNET-EXP 'shell profile=N' log")
    parser.add_argument("--timeout", type=float, default=8.0)
    parser.add_argument("--reconnect-delay", type=float, default=2.0)
    parser.add_argument("--json-out")
    parser.add_argument("--transcript")
    args = parser.parse_args()

    results = []
    transcript = []
    for run in range(1, args.runs + 1):
        client = None
        try:
            client = TelnetProbeClient(args.host, args.port, args.ttype, args.timeout)
            metrics = client.run(args.command, run)
        except Exception as exc:  # noqa: BLE001 - diagnostic harness
            metrics = Metrics(run=run, ttype=args.ttype, error=str(exc))
        finally:
            if client is not None:
                if not metrics.raw_hex and client.data:
                    metrics.raw_hex = bytes(client.data).hex()
                client.close()
        metrics.expectation = args.expect
        metrics.failures = expected_failures(metrics, args.ttype, args.expect,
                                             args.server_profile,
                                             args.server_requested)
        metrics.success = not metrics.failures
        results.append(metrics)
        transcript.append(metrics.text)
        print(json.dumps(metrics.__dict__, sort_keys=True, ensure_ascii=False))
        if run < args.runs:
            time.sleep(args.reconnect_delay)

    if args.json_out:
        with open(args.json_out, "w", encoding="utf-8") as handle:
            json.dump([m.__dict__ for m in results], handle, indent=2, sort_keys=True)
    if args.transcript:
        with open(args.transcript, "w", encoding="utf-8") as handle:
            handle.write("\n\n".join(transcript))
    return 0 if all(r.success for r in results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
