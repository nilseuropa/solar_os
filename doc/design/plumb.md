# Plumb: message dispatch for SolarOS

An implementation spec for a plumb service in SolarOS: a small central dispatcher that routes open requests between programs. An editor hands off a file to the reader, a shell opens a URL in the right app, a background job announces that mail arrived — every sender writes one small text message and lets the dispatcher resolve the destination, instead of programs knowing about each other.

The design descends from two sources. Plan 9's plumber (Rob Pike, *Plumbing and Other Utilities*, https://plan9.io/sys/doc/plumb.html) established the model: one central, language-driven dispatcher; messages passed as ordinary files; a pattern-action rules file; the principle that the contents of a message define its destination and the user never carries data from program to program. Volvelle — a Uxn/Varvara shell environment this project can host — narrowed that model to what fits a constrained single-user device, and fixed the wire grammar this document adopts: `to:`-addressed `key:value` messages, one open-request contract with bounded pending state, resolution by explicit address plus a small routing table, and honest drop-with-log failure. This document is freestanding: it states every normative rule in full, and is the authoritative definition of plumb for SolarOS. The grammar is intended to stay byte-compatible with Volvelle's; the grammar version marker (see Versioning) is the mechanism for evolving it deliberately, and an unplanned divergence between the two is a bug.

## The model in one paragraph

A sender writes a complete message file — a destination, a few `key:value` headers, optionally a free-form body — into a per-sender drop slot. The dispatcher's consumer drains drop slots on its tick, parses the message, resolves the destination through a routing table (direct target name, URI scheme, or file extension), and delivers the request: either by atomically staging an `open` file into the target's data directory and waking or creating the target's session, or, for targets that have not adopted the open-file convention, by encoding the request as command-line arguments at session creation. Senders never learn the outcome of background dispatch; failures are dropped with a log line. Targets consume an open request at boot, at resume, and on a delivery wake; they apply the keys they understand, ignore the rest, and delete the file.

## Scope

- A drop directory producers write message files into, one pending message per sender.
- A resolver mapping destinations, URI schemes, and file extensions to installed targets through a plain-text routing table.
- Delivery by atomic `open`-file staging plus session create/wake, or by argv at session create for targets that have not adopted the open-file convention.
- A shell `plumb` command and the degradation vocabulary for producers when the service is absent.
- Phase 3: `sys/plumb` synthesis in the Uxn module so Volvelle ROMs on SolarOS speak the identical contract.

Non-goals, each a deliberate omission inherited from the Volvelle narrowing of Plan 9; reinventing any of them here would fork the API: no ports or fan-out (single-instance device, one target per message); no regex rule language and no rule-driven message rewriting — the only transformations are the fixed scheme-to-target mapping, payload preservation, and path resolution (see Resolver and Open request); no `plumb start`/`client` command strings (launch is `session create`); no `click`-offset data winnowing; no MIME sniffing or content inspection; no OS-level URI handlers; no default-application registry.

## Versioning

The file `/.plumb/version` contains the grammar version as a decimal string followed by one newline — `1` for this specification. Producers and targets MAY read it to feature-detect the service; the consumer writes it when it starts. A future grammar change that breaks byte compatibility MUST bump the version; targets that see an unfamiliar version degrade to ignoring unknown keys, which the pass-through rule below already makes safe.

## Storage layout

All paths live on the default volume, following the `/.shell`, `/.inbox` dot-directory convention.

```text
/.plumb/
├── version             grammar version marker ('1')
├── drop/<sender>.msg   one pending message per sender id; a rename into place replaces it
├── routes              routing table: schemes and extensions to targets
├── targets             target registry: name to open-delivery directory ('-' = argv-only)
└── log                 append-only routing log, size-capped
```

- The consumer creates `/.plumb`, `version`, and `drop/` when the plumb service starts, and recreates any missing piece at startup. Producers never create them: an absent root means the service is unavailable (or has never run), and producers report that instead of silently bootstrapping a dispatcher that will never drain (see Degradation).
- `<sender>` is the sender's app launch name, lowercased, matched against `^[a-z0-9-]{1,24}$`; the shell sends as `shell`. Sender ids are self-claimed; the trust boundary is the filesystem, the same one every other SolarOS single-writer convention uses on this single-user device.
- `log` lines are whitespace-separated fields: `<ISO-8601 UTC|-> <verdict> <sender> <target|-> <detail>`. Verdicts: `delivered`, `superseded`, `dropped-unresolvable`, `dropped-malformed`, `dropped-busy`, `dropped-failed`. `detail` is free text; when the message carries an `id` nonce it is echoed as the final whitespace-free token `id=<nonce>`. The file is capped at 8 KiB; the consumer trims oldest lines when a write would exceed the cap.

## Message grammar

A message is a UTF-8 text file, at most 2048 bytes total:

```text
to: edit
src: shell
id: k3f9
wdir: /sdcard/notes
path: todo.md

optional free-form body
```

- Header lines are `key:value` with no space after the colon in well-formed producer output. The parser MUST tolerate optional space or tab after the colon, and MUST strip a trailing carriage return so CRLF producers parse; well-formed producers use LF line endings. Values are trimmed of leading and trailing space or tab after that tolerance; interior whitespace is preserved.
- The header is terminated by the first empty line; everything after it is the optional body, carried verbatim.
- A header key matches `^[a-z][a-z0-9-]*$`. `to:` names the destination explicitly — a target name or a scheme token (see Resolver). Every message must be dispatchable: `to:` is the primary address, with scheme dispatch of `url` (resolver step 3) and extension routing of `path` (resolver step 4) as the documented fallbacks when `to:` is absent.
- Reserved keys: `path`, `cursor`, `line`, `col`, `page`, `mode` (meanings under Open request). Conventional keys with defined SolarOS meanings, safe everywhere because unknown keys pass through: `url` carries a scheme-qualified URI (`to:`, when a scheme, holds the bare token such as `mailto:`; `url` holds the full payload such as `mailto:x@y`); `focus` controls foregrounding (see Delivery); `src` records the sender informationally — the drop file's name is the authoritative sender in the log, so a self-supplied `src` can never mislabel it; `id` is a sender-chosen nonce matched against `[A-Za-z0-9._-]{1,16}`, echoed in log lines so an interactive sender can correlate its own outcome; `wdir` records the working directory the message was composed in, so relative `path` values can be resolved. The transport keys `to`, `src`, `id`, `wdir`, and `focus` are host-consumed: the resolver strips them when building the open request or argv, because they describe the journey, not the content; `url` is payload and survives; the 255-byte value cap applies to it like any header, so longer `https://` URLs deliberately do not fit — long payloads travel as body text or a file reference, never as a header value.
- Validation rejects, never sanitizes. A message is `dropped-malformed` — unlinked, logged, never retried, no "best effort" cleanup — if: it is not valid UTF-8; a header key or value exceeds 255 bytes; there are more than 32 header lines; a header key or value contains a control character (`0x00`–`0x1f`, `0x7f`); a key is duplicated; a header key does not match the key grammar; an `id` value does not match the nonce grammar; a reserved numeric key (`cursor`, `line`, `col`, `page`) is not a non-negative decimal integer; `line` or `col` is `0`; `col` appears without `line`; a `focus` value is neither `yes` nor `no`; the body contains a NUL byte. The body may otherwise contain any valid UTF-8, including newlines and tabs, and header values may contain spaces (`wdir: /sdcard/My Notes` is fine — no transport key with spaces ever reaches argv, see Delivery). Rejection over sanitization keeps every delivered byte producer-authored.
- One message is the content of one complete file write performed as a staged rename: the producer writes `drop/<sender>.tmp` in full, then renames it to `drop/<sender>.msg`. A rename over an existing `.msg` replaces the pending message — at most one message is pending per sender, no queuing, no concatenation, no partial state; supersession of an unconsumed drop is by design ("the later write wins") and is not logged, because the consumer never observed the replaced message.
- The 2048-byte cap bounds the message; the resolver additionally enforces the caps on what it re-serializes (see Open request).

## Open request: the target-side contract

Delivery translates a message into an **open request**: the app-facing keys and body, re-serialized in host-written form and staged into the target's data directory as a file named `open`. The open request is the one semantic contract; a target sees the identical request shape regardless of whether it arrived as a plumb message, as staged `open` content, or as command-line arguments at launch.

- Host-written form: `key:value` headers with no space after the colon, in deterministic order — reserved keys first in the order `path`, `cursor`, `line`, `col`, `page`, `mode`, then other app-facing keys in first-appearance order — then one blank line, then the message body verbatim if present. The transport keys `to`, `src`, `id`, `wdir`, and `focus` never appear: `to` was consumed by resolution, `wdir` is redundant once `path` is resolved, and the rest are sender context. An open request therefore carries exactly the keys its target declared or understands, Volvelle-shaped.
- Re-serialization MUST fit the caps: at most 2048 bytes total, each key and value at most 255 bytes, no control characters in keys or values. Path resolution (below) happens before the cap check; a request that would exceed any cap is `dropped-malformed`.
- Reserved key meanings: `path` names content (see path resolution below); `cursor` is a byte offset into it; `line`/`col` are a one-based line and column position; `page` is a page number for paginated viewers; `mode` is a target-defined mode word. `cursor` and `line`/`col` are mutually exclusive — a message carrying both is `dropped-malformed`, and so is a `col` without a `line`; `page` combined with position keys is allowed and precedence is the target's.
- Path resolution: a relative `path` is joined against the message's `wdir` when present, then lexically normalized (`.` segments removed, `..` applied within the join); with no `wdir`, a relative `path` is joined against the target's data directory when the target has one (an open-dir registration); an argv-only target has no base, so a relative `path` with no `wdir` addressed to it is `dropped-malformed`. A `wdir` that is not an absolute path is `dropped-malformed`. Normalization is purely lexical and never rejects: `plumb ../x.md` is an ordinary relative path from the shell's directory, not an attack. The containment rule belongs to sandboxed producers, not to the resolver: the Uxn module (phase 3) validates ROM-originated paths against the ROM workspace root before writing the drop, because the ROM sandbox is the module's contract, and it records `wdir:` as that workspace root so the resolver's join stays inside it. A ROM-originated path beginning with `/` is workspace-rooted in ROM space; the module translates it to the host path under the workspace root before dispatch. A nonexistent path is not an error and is not checked: creating a new file at the requested location is a legitimate request, and existence is the target's business.
- Consumption rule, identical for every transport: at boot (or first paint after launch), at every resume from suspension, and on a delivery wake (the host's signal after staging into a live session), the target checks for `open` in its data directory; if present it claims the file by renaming it to `open.claim` and then reading it, applies the keys it understands, ignores unknown keys, and deletes the claim; if absent or malformed it silently skips — a normal launch. Rename-before-read closes the race where a new request staged during consumption would be deleted unread. The request wins over state restoration once: a reader opened at `page:3` shows page 3, not the last-read page; afterwards normal persistence resumes.
- One pending request per target: staging a new `open` atomically replaces an older undelivered one, and the resolver logs a `superseded` line for the lost request — two mail arrivals in a row leave one trace, not silence. The pending queue is bounded by construction: never a backlog of stale destinations.

## Routing table and target registry

`routes` — whitespace-separated triples, `#` comments, blank lines ignored:

```text
# kind   token      target
scheme   mailto:    messages
scheme   lxmf:      messages
scheme   geo:       maps
ext      .md        reader
ext      .txt       edit
ext      .rom       uxn
```

- `scheme` tokens end with a colon; matching compares the candidate's prefix up to and including its first colon, case-insensitively, so `MAILTO:` matches a `mailto:` route; `ext` tokens begin with a dot. First matching line wins; file order is preference order.
- Extension matching uses the last dot in the file name only (`notes.tar.gz` matches `.gz`), case-insensitively; a name with no dot matches nothing.
- Target names are matched against `^[a-z0-9-]{1,10}$`. This is the Volvelle slug grammar, adopted so a target name works identically whether the program answering is a native app or a Uxn ROM slug.
- The file is re-read when its content changes (revision check), not on a timer; parse errors are logged once per revision and that lookup fails, never silently misroutes.

`targets` — whitespace-separated pairs:

```text
# name     open-dir ('-' = argv-only)
reader     /sdcard/.apps/reader
edit       /sdcard/.apps/edit
uxn        -
```

- A registered directory means full open-file delivery: the resolver stages `open` there and wakes, foregrounds, or launches the target per the focus rules.
- `-` means argv-only: the target is launched with the request encoded as command-line arguments, and a request for a target that is already running cannot be delivered into the retained session — it is `dropped-busy` and logged. This is an honest failure, never a fake delivery or a forced restart; argv-only is a transitional registration for targets that have not adopted the open-file convention, and targets are expected to graduate (phase 2 adopts it for `reader` and `edit`).
- An unknown target name is not an error at parse time; existence is checked at dispatch (see Resolver).

## Resolver semantics

Evaluated in order, first match wins:

1. `to:` names an entry in `targets` — deliver to it.
2. `to:` is a scheme token found in `routes` — deliver to the routed target; the `url` key, when present, carries the payload.
3. No `to:`, but a `url` key whose scheme prefix is found in `routes` — deliver to the routed target, preserving `url` (this is the path `plumb mailto:x@y` takes).
4. No `to:` and no `url`, but a `path` key whose extension is found in `routes` — deliver to the routed target.
5. Otherwise the message is `dropped-unresolvable`: unlinked, logged. The log line is the only surfacing; background senders get no error channel, by design. Interactive senders correlate via their `id` nonce (see the shell command).

Existence is checked at dispatch, not at resolution: a grammar-valid `to:` target name that is absent from `targets` resolves as a direct address, and dispatch then looks it up — including against the ROM install tree, `<default-volume>/sys/app/<slug>/<slug>.rom` (the Volvelle install convention, SPEC §6.4). An installed ROM slug delivers argv-only: the ROM's directory is its plumb workspace, argv paths are workspace-relative (a host path from outside passes verbatim and the ROM's File-device sandbox fails it like any missing path), and a session the launcher already owns maps to `dropped-busy`.

Precedence when keys overlap follows the order above: explicit `to:` beats `url`, and `url` beats `path`. The order has a consequence worth stating: an `url` whose scheme is not routed makes the message `dropped-unresolvable` even when a routable `path` is also present — one payload per message, by design. A `url` arriving with a `path` is a URI plus an attachment-like file; the URI wins, the file reference passes through as an app-facing key for the target to use or ignore.

Two properties worth preserving from the Plan 9 original: dispatch is centralized, so every producer behaves the same and no app is in the routing business; and the resolver is data, not code — a user can add a scheme or extension mapping by editing a text file, with no reboot and no rebuild.

A possible later extension is an `Open As …` content-kind fallback: a message with content but no resolvable destination survives to a user-visible chooser that lists installed handlers by declared kind, and picking one rewrites the message with `to:<chosen>` and runs the normal delivery. Nothing above changes; it only widens step 5.

## Delivery semantics

For a resolved target:

- Open-dir target: stage `<open-dir>/open.tmp` and rename to `<open-dir>/open` — same-volume rename is atomic, so a target reading the file sees either the complete old or the complete new content, never a torn mix — replacing any undelivered request (`superseded` logged). Then:
  - Session live (running): deliver a wake event to it; the consumption rule fires. This happens whatever the session's foreground state, so a foregrounded target cannot miss a request. `focus:yes` additionally foregrounds it immediately — this is the rule for a live backgrounded session; `focus` unset or `no` delivers the wake without touching focus.
  - Session suspended (backgrounded on the same display or parked): a wake does not un-suspend it — suspended sessions execute nothing by design, and waking the worker for every announcement would burn battery. The request stays staged and delivers at the session's next resume. `focus:yes` overrides: the host resumes (and thereby shows) the session now.
  - No session: create the session through the shell's session-create path; the target consumes at boot. Session creation is inherently visible — launching a target shows it, whatever `focus` says.
- Focus: user action gets focus, machine dispatch does not. Interactive producers (the shell `plumb` command, the Files "Open with" flow) set `focus:yes`; background producers (apps, jobs, ROMs) leave it unset, so an announcement appears when the user next looks at that app instead of yanking the display. Any sender can set `focus:yes` — that is the filesystem trust boundary, consistent with every other self-claimed field here — and the log records the sender, making abuse traceable.
- Argv-only target with no session: create the session with argv built from the app-facing keys only — transport keys (`to`, `src`, `id`, `wdir`, `focus`) are stripped first. Encoding: the first argument is the resolved absolute `path`, then `+<N>` for `cursor`, `+<L>:<C>` for `line`/`col` (a `line` without `col` encodes as `+<L>:1`), `p<N>` for `page`, then `key=value` tokens for every remaining key including `mode` and `url`. Example: `session create edit display0 /sdcard/notes/todo.md +12:5`. Resolution before encoding applies to argv targets too: a relative `path` is always joined against `wdir` first — an argv-only target has no data directory to fall back to, so that case is `dropped-malformed` per path resolution — and the target never depends on the consumer's working directory. Because argv tokens are unquoted, an app-facing value containing whitespace or beginning with `-` cannot be encoded — such a message to an argv-only target is `dropped-malformed`; the same rule denies a leading-dash path the argument-injection it would enable. A message with no `path` is not encodable for an argv-only target and is `dropped-malformed`.
- Argv-only target already running: `dropped-busy`, logged, message unlinked.
- Session creation failure (refused, unknown app): `dropped-unresolvable`; failure after acceptance (out of memory, worker admission refusal): `dropped-failed`.

Successful delivery makes no user-visible announcement of its own — no notification, no inbox publish, no focus change beyond the focus rules above. The log always records the verdict and detail; interactive senders read it, background consumers ignore it. `delivered` means dispatched — staged and woken, or launched — never consumed; consumption is the target's business and unobservable to the resolver.

## Consumer semantics

<<<<<<< HEAD
The drain runs in the shell/application service on its poll, pulsing on filesystem change: one `stat` of the drop directory and the two routing tables per poll — a full drain only when one moved, when a producer posted since the last pass (the staged rename nudges the consumer so interactive senders see their outcome on the next pass instead of waiting a full tick), or after a bounded fallback (thirty seconds) that also bounds the FAT two-second mtime granularity, which a staged write inside the observed bucket can otherwise hide until unrelated activity. Producers compiled with the dispatcher nudge exactly; filesystem-only producers (ROMs, scripts) ride the stat path. The cost budget is deliberate: a steady-state tick makes those three stat calls and nothing else; the routing tables are read and re-parsed only when they changed. Large buffers — the table text, the raw drop text, the parsed message, and the open-request/argv scratch — live in the dispatcher's state, not the task stack, so the consumer frame stays small:
||||||| parent of a2d33a85 (Wake the plumb dispatcher through a native post service)
The drain runs in the shell/application service on its poll, pulsing on filesystem change and user presence. The cadence is activity-aware: while the user is active (input within the last ten seconds) the pulse runs at one second; when idle it doubles per quiet observation up to a cap set by the effective power profile — thirty seconds on `performance`, a minute on `balanced`, two and a half minutes on `battery`, five minutes on `lowpower` — and the whole poll is skipped while the board is suspended. A full drain only happens when the drop directory or a routing table moved, when a producer posted since the last pass (the staged rename nudges the consumer so interactive senders see their outcome on the next pass instead of waiting a tick), or when the capped interval elapses — which also bounds the FAT two-second mtime granularity that a staged write inside the observed bucket can otherwise hide until unrelated activity. Producers compiled with the dispatcher nudge exactly; filesystem-only producers (ROMs, scripts) ride the stat path and the cap. The cost budget is deliberate: a steady-state tick makes those three stat calls and nothing else; the routing tables are read and re-parsed only when they changed. Large buffers — the table text, the raw drop text, the parsed message, and the open-request/argv scratch — live in the dispatcher's state, not the task stack, so the consumer frame stays small:
=======
The dispatcher sleeps between signalled requests: producers signal it through the native `plumb` service (`post` stages the drop message and wakes the consumer), and the drain runs synchronously in the shell runtime's next pass — resolve, deliver, launch the target — before sleeping again. The directory watcher that would also serve writers that cannot signal (a PC writing into the volume over USB MSC) is a separately enabled opt-in; without it, table edits and unsignalled writers apply at the next request's dispatch. The cadence is activity-aware: while the user is active (input within the last ten seconds) the pulse runs at one second; when idle it doubles per quiet observation up to a cap set by the effective power profile — thirty seconds on `performance`, a minute on `balanced`, two and a half minutes on `battery`, five minutes on `lowpower` — and the whole poll is skipped while the board is suspended. A full drain only happens when the drop directory or a routing table moved, when a producer posted since the last pass (the staged rename nudges the consumer so interactive senders see their outcome on the next pass instead of waiting a tick), or when the capped interval elapses — which also bounds the FAT two-second mtime granularity that a staged write inside the observed bucket can otherwise hide until unrelated activity. Producers compiled with the dispatcher nudge exactly; filesystem-only producers (ROMs, scripts) ride the stat path and the cap. The cost budget is deliberate: a steady-state tick makes those three stat calls and nothing else; the routing tables are read and re-parsed only when they changed. Large buffers — the table text, the raw drop text, the parsed message, and the open-request/argv scratch — live in the dispatcher's state, not the task stack, so the consumer frame stays small:
>>>>>>> a2d33a85 (Wake the plumb dispatcher through a native post service)

- Startup sweep: at service start the consumer deletes stray `drop/<sender>.tmp`, `drop/<sender>.claim`, and `open.tmp` files left by a crash, and any undelivered `open` file in each registered target directory (one log line per sweep), so no staged garbage survives a crash and no stale request from before the restart surprises a later manual launch — SolarOS sessions do not survive a shell-service restart, so no live target can still owe a consumption. While the service runs, unclaimed `open` files are never swept: they are legitimate pending requests their targets will consume. Because the sweep can race a producer that is mid-write when the service restarts, a producer whose rename fails rewrites its `.tmp` and retries the rename once.
- Scan `/.plumb/drop/` page-wise (a bounded listing per pass, rescan from the top after each delivery since removals shift the listing); for each `<sender>.msg`: claim it by renaming to `<sender>.claim`, read whole, parse, resolve, deliver, then delete the claim. Rename-before-read closes both drop-side races: a producer's staged write is never observed half-written (the rename is the commit point), and a replacement renamed in after the claim becomes the next pending message rather than being lost. An over-long sender id can never be claimed; the file is removed and logged `dropped-malformed` rather than blocking the queue behind it.
- A zero-byte `.msg` is a protocol violation — the staged rename makes an empty commit impossible — and is deleted and logged `dropped-malformed`. A malformed message likewise: nothing is ever retried, there is no retry queue and no dead-letter directory.
- The consumer keeps a small RAM record per target — the sender and `id` nonce of the last request it staged into that target's directory. When staging replaces an existing undelivered `open`, the `superseded` line names the replaced request from that record; after a restart the record is gone and both fields log as `-`. The staged `open` cannot carry this identity: transport keys are stripped by design.
- At most one message is dispatched per file; a file is never split across ticks.

## Producers

- Shell command `plumb`, mirroring Plan 9's plumb(1) surface narrowed to the message grammar:
  - `plumb todo.md` — records `path:todo.md` and `wdir:<cwd>`, dispatches through the extension table.
  - `plumb mailto:x@y` — the token's prefix matches the scheme grammar, so it is recorded as `url:mailto:x@y` and dispatched through the scheme table; no `to:` is needed.
  - `plumb to:edit path:todo.md line:32` — explicit headers.
  - `plumb to:edit -- extracted text` — headers before `--`, body after.
  - Token parsing rule, checked in order: a token containing no colon is a file path recorded as `path:<token>`; a second colon-less token is a usage error. A token whose value part begins with `//`, or whose pre-colon word names a scheme present in `routes`, is a URI payload recorded as `url:<token>` — except when that word is a reserved or transport key name, which is always a header, so `plumb path://server/x` sets the `path` key and routes cannot shadow keys like `path` or `to`. Otherwise a token containing a colon whose pre-colon text matches `^[a-z][a-z0-9-]*$` is a `key:value` header. Body text is only what follows `--`; a stray unparsable token before `--` is a usage error. Under this rule `plumb todo.md` records a path, and `plumb mailto:x@y` is a payload whenever `mailto:` is routed, a header if it is not.
  - The command always records `src:shell`, generates an `id` nonce, and sets `focus:yes` — it is an interactive user action, the one case where taking focus is the point.
  - Outcome is read from the log by sender plus nonce: all interactive shells share the single `shell` sender and drop slot, so the match requires the sender field `shell` and the trailing `id=<nonce>` token. The command polls the log tail, yielding to the scheduler between polls (it must never busy-wait or block the loop that runs the consumer tick), until a matching line appears or a bounded timeout of two consumer ticks expires, then prints per the verdict mapping below — the timeout row exists because a slow session create or a replaced drop can outlive the wait. `plumb: not available` when `/.plumb` is absent.
- Native apps and jobs write `/.plumb/drop/<name>.msg` with the staged-rename protocol directly; messaging and mail jobs announcing arrivals is the classic newmail pattern from the Plan 9 paper — they stage `focus`-less requests against the inbox-bearing app instead of foregrounding anything.
- The Files app "Open with" flow routes through the extension table instead of a hardcoded opener mapping; as a user-initiated action it sets `focus:yes`, like the shell.
- Uxn module (phase 3): ROM writes to its mounted `sys/plumb` instance are copied to `/.plumb/drop/<slug>.msg` with the staged-rename protocol (one write operation = one message; a fresh name write truncates, i.e. replaces); the module records `wdir:` as the ROM workspace root, enforces the workspace containment of ROM-originated paths itself, and translates ROM-absolute paths to host paths under the workspace before dispatch. It delivers open requests as the ROM workspace's `open` file and as argv at launch and resume, using workspace-relative paths. This makes Volvelle ROMs on SolarOS conform to the same contract with no ROM-visible difference from a native Volvelle host, and no Varvara device semantics are touched — `sys/plumb` is a host-synthesized file, so a stock VM is unaffected. The module dispatches only after observing a write of at least one byte — a ROM that opens `sys/plumb` and writes nothing stages nothing, so no empty drop is ever renamed. When a resolved path lies outside the ROM's workspace — content that arrived from a native app, say — the module stages the request verbatim with the host path; the ROM's File-device sandbox then fails it exactly like any missing path, and the ROM renders its honest missing-content state.

## Shell verdict mapping

| Verdict | `plumb` output |
|---|---|
| `delivered` | `plumb: delivered to <target>` |
| `dropped-unresolvable` | `plumb: no handler for <token>` (exit status 1) |
| `dropped-busy` | `plumb: <target> is running (open files unsupported)` (exit status 1) |
| `dropped-malformed` | `plumb: message rejected` (exit status 1) |
| `dropped-failed` | `plumb: failed` (exit status 1) |
| timeout | `plumb: no response (message may be queued)` (exit status 2) |

`superseded` lines are audit-only: they name the replaced request, which already has its own verdict line, so a polling sender never matches one.

## Degradation

- Service absent (`/.plumb` root missing, consumer not built in): producers report unavailability — shell prints `plumb: not available`; GUI verbs render `[ NO PLUMB ]` — and continue standalone. Nothing queues, because delivery needs a live consumer; producers never create the root themselves, so absence stays a truthful signal. Targets that have adopted the open-file convention are the exception: producers that know their destination stage the `open` request straight into the target's data directory — the editor consumes it at boot, resume, and wake — so those handoffs work on every build, with the dispatcher reserved for unknown-destination routing. The web view-source and less edit-handoff verbs stage directly this way when the package is absent; their status lines say the request is staged rather than delivered.
- Routes or targets missing or unparseable: the affected lookup fails; parse errors are logged once per revision, not per message.
- Log write failure is silent; routing never depends on the log.

## Bounds summary

| Bound | Value |
|---|---|
| Message file total | 2048 bytes |
| Header key or value length | 255 bytes |
| Resolved `path` value | 255 bytes |
| Re-serialized open request total | 2048 bytes |
| Header lines | 32 |
| `id` nonce | `[A-Za-z0-9._-]{1,16}` |
| Target/slug name | `^[a-z0-9-]{1,10}$` |
| Sender id | `^[a-z0-9-]{1,24}$` |
| Pending messages | one per sender drop file |
| Pending open requests | one per target |
| Log | 8 KiB, oldest-trimmed |

## Testing

Host tests under `tests/host/`, no device required:

- Message parser: grammar acceptance, space/tab and CRLF tolerance, value trimming, caps, control characters, duplicate keys, key-grammar rejection, invalid UTF-8, header/body split, NUL in body, nonce grammar, `to:` handling, token classification (bare-filename token and second-bare-token usage error, `--` body handling, `path://` shadowing, routed scheme payload, unrouted scheme words as headers), non-numeric and zero `line`/`col`, `col` without `line`, invalid `focus` value.
- Path resolution and joining: `wdir` join, `.`/`..` normalization without rejection, `wdir` containing spaces, non-absolute `wdir` rejection, missing `wdir` (join against an open-dir target's data directory; `dropped-malformed` for argv-only targets), resolved-length cap.
- Routes and targets parsing: comments, first-match-wins, last-dot case-insensitive extension match, no-extension and multi-dot names, malformed lines, revision re-read.
- Resolver: direct target, `to:` scheme dispatch, `url`-only scheme dispatch, `url`-beats-`path` precedence, extension routing, unresolvable drop, busy-argv-only drop, `cursor` with `line` rejection.
- Delivery: staged atomic open write, replace-pending with `superseded` log, transport-key stripping from open and argv, argv encoding (`+N`, `+L:C`, missing col default, `pN`, `key=value`), absolute-path resolution for argv targets, whitespace and leading-dash values rejected, missing path on argv-only rejected, focus defaults per producer class, `focus:yes` foregrounding a live backgrounded session, suspended-session staging without wake.
- Consumer: startup sweep of orphaned `.tmp` and `.claim` files and of stale `open` files at service start, claim rename before read, replacement-after-claim survival, zero-byte and malformed delete-and-log, one-dispatch-per-file, superseded identity record including post-restart `-`.
- Target side: rename-to-claim consumption, request staged during consumption survives.
- Log: verdicts including `superseded` and `dropped-failed`, sender/target fields, drop filename authoritative over `src`, `id=<nonce>` echo, cap and oldest-trim behavior, shell sender-plus-nonce correlation, poll timeout with a busy consumer and its output row, shell yield between polls.

## Implementation notes

- New module `solar_os_plumb.{h,c}` in the shell service boundary: parse, resolve, deliver; the consumer tick and the `plumb` command attach it to the shell/application service, which already owns the session registry and session-create path — the same ownership reason the resolver cannot be a background job (the native application ABI exposes session list/foreground/close queries but no session-create, which only the shell has).
- Facilities used: `fs` table (`stat`, `scandir`, `write`, `truncate`, `rename`, staged replace), application service session queries, foreground requests, and wake delivery, the scheduler tick. No new dependencies; the pattern matcher is prefix/suffix/exact only. Shell-command polling yields with short task delays between log reads, following the existing pattern in the shell's polling commands.

## Phases

1. Core service: drop directory with staged-rename protocol, parser, resolver, routes/targets, open-file and argv delivery with focus rules, consumer tick with startup sweep, log with nonce correlation, shell `plumb` command, host tests.
2. Integration: Files "Open with" routing; `reader` and `edit` adopt the open-file convention and register open directories — the reference implementations that retire the `dropped-busy` argv-only ceiling for the two most-plumbed targets.
3. Uxn module: `sys/plumb` synthesis and workspace `open` delivery with `wdir` mapping and workspace containment, closing the loop with Volvelle ROMs.

## References

Provenance for the design; everything normative is stated above.

- Rob Pike, *Plumbing and Other Utilities*, Bell Labs — https://plan9.io/sys/doc/plumb.html — the origin of the model: central language-driven dispatcher, file-based messages, contents-defined destination.
- Volvelle specification corpus — rngit `rns://…/public/volvelle` (`SPEC.md` §2.3 and §6.3, `docs/launcher.md` §2.8, `docs/app.md` §7.6, `docs/utility.md` §7.5, `docs/comms.md` §6, `docs/platform_solaros.md`) — the narrowed API this spec mirrors byte-for-byte.
- SolarOS: `doc/manual/native-app.md` (app contract, argv, sessions), `doc/manual/sessions.apps.md`, `doc/manual/app.uxn.md`, `include/solar_os_native_application_abi.h` (session queries).
