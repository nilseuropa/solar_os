+++
id = "commands"
title = "Shell command reference"
section = "shell"
summary = "Complete syntax, behavior, and examples for built-in shell commands"
aliases = ["command", "shell"]
keywords = "shell commands syntax examples files network hardware ota sessions jobs"
packages_any = []
+++
# SolarOS Shell Commands

Built-in commands depend on the firmware flavor and board; `commands` lists those
installed. See [apps.md](apps.md) for foreground applications.

## Shell Conventions

Tables fit the terminal width on display and port shells. Wide rows may be
clipped; widen a port terminal to see missing columns.

Paths are resolved relative to the current shell directory. The default storage
volume is presented as `/`. On SD-backed boards, the primary SD card volume also
has the internal mount path `/sdcard`, and the internal flash volume is mounted
at `/flash`. On boards without SD support, internal flash is mounted as `/`.

When the path displayed in the shell prompt exceeds half the terminal width,
the prompt shows only the last directory, such as `/logs/`. The working
directory and relative path resolution remain unchanged.

Wildcard patterns are supported by selected filesystem commands, for example
`*.txt`.

Tab completion covers commands, subcommands, filesystem paths, job names, port
names, and stream IDs where the command exposes enough structure.
Completed paths that contain spaces are inserted as quoted shell tokens.
For `ssh` and `scp`, it also reads host aliases from `/.ssh/hosts`. An explicit
`user@` prefix is preserved; a unique SCP host match appends `:` for the remote
path.

On display shells and VT100 port shells, `Backspace` removes the character
before the command-line cursor. `Delete` removes the character under the cursor
without moving it; it does nothing at the end of the line.

`Ctrl+V` pastes the shared SolarOS clipboard at the command-line cursor. Line
breaks and tabs become spaces, and a paste stops at the shell input limit; it
never executes a command by itself.

Invalid input is reported as a specific problem followed by only the relevant
usage line. Close, unambiguous command and subcommand typos include a `did you
mean` hint; SolarOS never runs the suggested command automatically. Missing,
unexpected, and invalid arguments identify the affected argument and its
expected form. Passwords, tokens, and other credential values are redacted.

Quotes and backslash escapes are checked before a command runs. Unterminated
quotes, a trailing backslash, too many arguments, and unsupported shell
operators such as `|`, `>`, `&&`, and `;` reject the complete line. URLs and
ordinary argument text containing punctuation remain valid.

Shell scripts use the `.sh` extension. Run one with `sh <file>` or invoke its
path directly; for example, `./somescript.sh` is equivalent to
`sh ./somescript.sh`. SolarOS storage does not require an executable permission
bit for this shorthand. Use `echo` for script progress messages and `wait` to
insert a whole-second delay between commands. `wait` does not put the device
into light sleep. A foreground application
launch ends the current script; the script does not resume after the application
closes.

History is kept in memory and cached at `/.shell/history` when storage is
available. Setup commands that take credentials are not kept. For `job start`,
the values of options the job declares as secrets are replaced with `****`, as
in `job start telnetd --password ****`; type the value again after recalling
such a line. Abbreviated or slightly misspelled options, such as `--pass`, are
masked too. A value wholly in quotes is masked by itself, so
`job start telnetd --password "my secret" 2323` keeps the port. Without quotes,
the mask covers everything up to the next word that starts with `-`, because
the password may contain spaces. Quote the whole password, not part of it: in
`--password "my" secret`, the word `secret` is kept.
A start with arguments is not kept when no job has that name, or when two words
in a row look like secret options, as in `--user --pass --password secret`.
Values passed to an alias or written in a script are not recognized. Neither is
a line whose `job start` is misspelled or quoted as one argument, as in
`job strat telnetd --password secret`: it is kept as typed, password included.
The optional user alias file follows the default storage volume:

```text
/.shell/alias
```

Playground separately maintains `/.shell/playground`. Do not edit that file;
installing, updating, or uninstalling community applications regenerates it.

The startup script source is selected with `setterm startup [auto|flash|sd]`
and is stored in NVS. `auto` is the default, including after `nvs clear`: it
uses a mounted board-owned SD card when available and otherwise falls back to
internal flash. `flash` and `sd` are explicit selections without fallback. On
an SD-capable board, the paths are `/flash/.shell/startup` and
`/sdcard/.shell/startup`; on a board without SD, internal flash is mounted at
`/`, so its path is `/.shell/startup`. The script runs once per boot on the
first startup-enabled shell. Shell sessions created by that script do not run
it again.

Use `python --headless /path/setup.py` for a startup step that runs Python
before the next shell command. A plain `python` launch opens the foreground
application and ends that startup script invocation.

The device user and hostname are stored in NVS and configured with `identity`.
The user is also the default remote username used by `ssh` and `scp` when
`user@host` is not supplied.
On the first boot after upgrading, existing `/.solar/user` and
`/.solar/hostname` values are imported when the corresponding NVS value is not
already set.

The display-shell app exit chord is `CTRL+ALT+DEL`. Port shells use `Ctrl+]`.

## Shell Control

| Command | Usage | Description |
| --- | --- | --- |
| `commands` | `commands` | List built-in shell commands. |
| `help` | `help [TOPIC]`; `help command.status`; `help status`; `help update`; `help reset` | Browse the package-aware manual or manage its signed exact-version SD copy. `command.status` escapes the maintenance keyword. |
| `man` | `man TOPIC`; `man -k QUERY...`; `man --list` | Read or search the package-aware SolarOS manual. |
| `clear` | `clear` | Clear the active shell terminal. |
| `echo` | `echo [text...]` | Print the arguments separated by spaces, followed by a newline. Quotes preserve spaces and are not printed. |
| `wait` | `wait <seconds>` | Pause the calling shell or shell script for 0 through 86400 seconds. |
| `watch` | `watch [-n seconds] <command> [args...]` | Repeat another shell command until `Esc`, `q`, or the app-exit key is pressed. |
| `sh` | `sh <file>` | Run a simple SolarOS shell script from storage. |
| `exit` | `exit` | Close the current UART, USB CDC, or telnet shell when another interactive shell remains. |
| `reboot` | `reboot` | Restart the board. |
| `nvs` | `nvs status` | Show the default NVS partition size, entry usage, and namespace count. |
| `nvs` | `nvs list [namespace]` | List non-empty namespaces and their entry usage, or list one namespace's keys, types, sizes, and storage cost. Values are never displayed. |
| `nvs` | `nvs erase <namespace> [key]` | Erase one key or all data in one namespace, then reboot. |
| `nvs` | `nvs backup [file]` | Back up the complete NVS partition to disk. The default is `/.solar/nvs.bin`. |
| `nvs` | `nvs restore [file]` | Validate and restore a complete NVS backup, then reboot. The default is `/.solar/nvs.bin`. |
| `nvs` | `nvs clear` | Erase all NVS-backed settings and reboot immediately. |
| `sessions` | `sessions` | List display app sessions, display shell sessions, and port shell sessions. |
| `fg` | `fg [session-id]` | Resume a display session or a port-owned app on its owning terminal. Without an ID, restore the calling port shell's most recently suspended app. |
| `close` | `close <session-id>` | Close a display app, display shell, or retained port app, or stop a port shell session. The final interactive shell cannot be closed. |
| `inbox` | `inbox` | Open the universal incoming-message browser. |
| `inbox` | `inbox status` | Show universal incoming-message counts and storage status. |
| `inbox` | `inbox list [all\|unread]` | List newest messages first. |
| `inbox` | `inbox read <id>` | Print one message and mark it read. |
| `inbox` | `inbox delete <id>` | Delete one message by its decimal ID. |
| `inbox` | `inbox clear` | Remove every message. |
| `inbox` | `inbox post <source> <message>` | Post a message from a shell script or for testing. |
| `inbox` | `inbox notify [on\|off\|test]` | Show, persist, disable, or test the Inbox notification sound. It defaults to on and is unavailable on boards without audio output. |
| `plumb` | `plumb <path\|url>`; `plumb to:APP path:FILE [position:+LINE:COL] [-- body]` | Send a request to the running Plumb job. Use `job start plumb` first. The job resolves explicit target names, URI schemes, and file extensions using its configuration. See [Plumb](plumb.md). |
| `contacts` | `contacts` | Open the searchable provider-neutral contact browser. |
| `contacts` | `contacts status` | Show contact, endpoint, persistence, PSRAM, and opaque-credential counts. |
| `contacts` | `contacts list [all\|discovered\|trusted\|blocked]` | List contacts, optionally filtered by endpoint trust. |
| `contacts` | `contacts show <contact-id>` | Show a contact and its bounded provider endpoints. |
| `contacts` | `contacts rename <contact-id> <name>` | Change the local contact display name. |
| `contacts` | `contacts trust <contact-id> [endpoint-id]` | Trust one endpoint or every endpoint on a contact. |
| `contacts` | `contacts block <contact-id> [endpoint-id]` | Block one endpoint or every endpoint on a contact. |
| `contacts` | `contacts remove <contact-id>` | Remove a contact and all its endpoints. |
| `contacts` | `contacts link <target-contact-id> <source-contact-id>` | Move the source endpoints into the target and remove the source contact. |
| `messages` | `messages` | Open the tabbed instance, connection, and message manager. |
| `messages` | `messages status` | Show archive, persistence, drop, and live provider state. |
| `messages` | `messages conversations` | List provider-neutral conversations and unread/security state. |
| `messages` | `messages list <conversation-id>` | List retained messages and their stable hexadecimal IDs. |
| `messages` | `messages send <conversation-id> <text> [--allow-untrusted]` | Queue an outbound message; discovered direct endpoints require the explicit flag. |
| `messages` | `messages read <conversation-id>` | Mark a conversation and its linked Inbox entries read. |
| `messages` | `messages delete <message-id>` | Delete one retained message and its linked Inbox projection by hexadecimal ID. |
| `messages` | `messages delete-conversation <conversation-id>` | Delete one local conversation and its history. Look up its ID with `messages conversations`. |
| `messages` | `messages clear <instance\|instance-id\|all>` | Clear retained history and owned Inbox projections, including for removed instances. Unrelated Inbox sources remain. |
| `messages` | `messages remove <instance\|instance-id>` | Remove a provider instance, connection credentials, pending sends, history and Inbox notifications. |
| `messages` | `messages outbox` | List pending outbound requests in queue order. |
| `messages` | `messages cancel <message-id>` | Cancel a queued outbound message by the hexadecimal ID printed by `list` or `send`. |
| `outbox` | `outbox [list]` | List pending outbound messages. Sent and failed messages remain in conversation history, not Outbox. |
| `outbox` | `outbox cancel <message-id>` | Cancel one pending message by hexadecimal ID. |
| `gateway` | `gateway status` | Show gateway configuration, connection state, and traffic counters. |
| `irc` | `irc add <instance> <host> <port> <nick>`; `irc set <instance> <host> <port> <nick>` | Save an IRC server profile on mounted storage. |
| `irc` | `irc status`; `irc connect\|disconnect <instance>` | Inspect or enable individual IRC connections maintained by `irc-sync`. |
| `irc` | `irc remove <instance>` | Remove an IRC instance, its credentials, history and associated Inbox notifications. |
| `irc` | `irc join\|query <instance> <channel\|nick>`; `irc leave <conversation-id>` | Open rooms and private conversations through shared Messaging. |
| `irc` | `irc sasl <instance> <account> <password>`; `irc sasl <instance> off`; `irc pass <instance> <password\|off>`; `irc ca <instance> <PEM-path\|default>` | Set optional authentication and TLS trust. See `man messaging.irc`. |
| `sc2` | `sc2 id`; `sc2 status` | Show this device's SC2 end-to-end identity (device ID, fingerprint, prekeys) and the service state. Creates the identity on first use. See `man python.sc2`. |
| `sc2` | `sc2 safety <peer>` | Show the safety number shared with a stored peer, to compare out of band. `<peer>` is a 32-hex device ID, a unique prefix (6+ hex digits) of a known peer, or an alias. |
| `sc2` | `sc2 verify <peer>`; `sc2 unverify <peer>` | Mark the safety number with a peer as compared (or take that back). Chat shows sc2 DMs as `(verified)` or `(unverified)`; the record is kept in the SC2 store (up to 64 peers). Verifying needs the peer's keys (message it first). |
| `sc2` | `sc2 alias`; `sc2 alias <name> <peer>`; `sc2 alias <name> off` | List, save or delete peer nicknames (up to 16, in the SC2 store) for `sc2 safety` and `messages query <sc2-instance> <peer>`. |
| `sc2` | `sc2 selftest`; `sc2 bench [n]` | Run the SC2 known-answer and two-device session tests in RAM, or time the primitives and a DM/room round trip. Neither touches stored keys. |
| `sc2` | `sc2 room create ["name"]` / `sc2 room invite <room-id\|name>` / `sc2 room join <sc2i:...\|@file>` / `sc2 rooms` | Create a private SC2 room, print its invite again, join with an invite, or list names, IDs and state. Quote names containing spaces (up to 48 UTF-8 bytes). Admission requires a valid end-to-end invite proof. Then `messages send <conv> <text>`; `messages leave <conv>` leaves. SC2 commands, peers and rooms support Tab completion. See `man messaging`. |
| `gateway` | `gateway configure <url> [token]` | Save gateway connection settings. The gateway uses the global SolarOS user identity. |
| `messages` | `messages classes` / `messages instances` | List available provider classes or configured instances. |
| `messages` | `messages add gateway <name> <url> [token]` | Save an independent Gateway instance. Enable it with `messages connect <name>` and start `gateway-sync`. |
| `messages` | `messages configure <name> <url> [token]` | Change a Gateway instance's connection settings. |
| `messages` | `messages add irc <name> <host> <port> <nick>` | Save an independent native IRC connection. |
| `messages` | `messages add meshcore <name> radio <radio> <profile>` | Save a MeshCore instance on a local radio. |
| `messages` | `messages add meshcore <name> ble <address> <type> [pin]` | Save a MeshCore companion binding. |
| `messages` | `messages add link <name> <transport>` | Bind an independent Chat projection to a named Link transport. |
| `messages` | `messages add sc2 <name> <domain> [admit] [key=<b64>]` | Add an SC2 relay from its signed descriptor at `https://<domain>/.well-known/solaros-relay` (CA and host name checked; never plain HTTP). The relay key (and the fallback relays and their keys) are pinned; every login must prove the key, a different key is refused. `key=` must match the descriptor when given. `messages configure <name> key <b64>\|off` changes the pin. See `man messaging`. |
| `messages` | `messages add sc2 <name> chats://<host>:<port>[#pin=sha256/<b64>] [admit]` | Save a disabled SC2 end-to-end relay instance. Enable it with `messages connect <name>` and start its worker with `job start sc2-sync`; `messages disconnect <name>` disables it. `messages configure <name> admit <code>\|off` or `pin <pin>\|off` change it; `fallback <url> [<url> <url>]\|off` sets up to three fallback relays (failover and return to the primary; `sc2 relay` shows which is in use). With a pin, the pinned key alone authenticates the relay (self-signed certificates work); without one the CA bundle is used. See `man messaging`. |
| `messages` | `messages add lxmf <name> [display-name]` | Add an LXMF identity with its own delivery address; the first Reticulum start creates `lxmf`. |
| `gateway` | `gateway connect [url] [token]` | Enable gateway synchronization, optionally updating settings. |
| `gateway` | `gateway disconnect` | Disable gateway synchronization. |
| `gateway` | `gateway rooms` | List known and joined gateway rooms. |
| `gateway` | `gateway join\|leave\|delete <room>` | Queue a gateway-specific room operation. |
| `email` | `email` | Open the IMAP and SMTP email app. |
| `email` | `email status` | Show incoming and outgoing account settings, local message counts, and the last sync error. |
| `email` | `email configure imap <imaps://host[:port]> <user> <password> [mailbox]` | Save an IMAPS account; the default mailbox is `INBOX`. |
| `email` | `email configure smtp <smtps://host[:port]\|smtp://host[:port]> <user> <password> [from]` | Save a TLS SMTP submission account. The sender address defaults to the username. |
| `email` | `email sync` | Start a one-shot mailbox synchronization. |
| `email` | `email forget` | Remove both saved accounts and the local email list. |
| `rtsp-auth` | `rtsp-auth` | List stored RTSP client accounts (host, port, username; never the password). |
| `rtsp-auth` | `rtsp-auth set <host[:port]> <user> <password>` | Save a Basic/Digest account used when an `rtsp` URL has no inline userinfo. Four accounts. |
| `rtsp-auth` | `rtsp-auth clear [host[:port]]` | Remove one stored account, or every account when the host is omitted. |
| `pocsag` | `pocsag status` | Show POCSAG receiver configuration, counters, correction statistics, and RSSI. |
| `pocsag` | `pocsag send <radio> <frequency-hz> <baud> <ric> <message> [alpha\|numeric] [normal\|inverted] [function]` | Encode and transmit one POCSAG page. |

`nvs status` distinguishes raw free entries from entries currently available
for new data; use the available count when diagnosing a failed NVS write.
`nvs list` does not display values, so credentials and other secrets are not
printed. Namespace entry totals include the namespace record itself. Clearing a
namespace removes all of its keys, but ESP-IDF retains its one-entry namespace
record. `nvs erase` reboots after a successful change because running services
can cache NVS-backed settings. Use `nvs backup` before erasing unfamiliar
namespaces or keys.
`nvs backup` writes a versioned, CRC-protected image of the complete default NVS
partition. The file contains unencrypted credentials and settings, so protect
it like a password. `nvs restore` accepts only a complete backup for the current
NVS partition address and size, verifies its CRC before changing flash, verifies
the written partition again, and reboots. `nvs clear` erases the complete
default NVS partition, including identity, Wi-Fi and BLE state and remaining
service settings, then reboots. Migrated Chat credentials, radio profiles, and
ESP-NOW peers are files on mounted storage. Files on SD or the internal
FAT filesystem are not affected.

Sessions are foreground application state plus shell instances attached to a
display target or byte-stream port. Background services such as log followers,
SLIP, DAQ, and HTTP serving are jobs and are controlled with `job`.

Scripts are intentionally simple. `sh` skips blank lines and lines whose first
non-space character is `#`, then executes each remaining line as a normal shell
command. Diagnostics produced through the common command parser include the
script path and line number. A failed or malformed command does not execute, and
the script continues with its next line; `exit` stops the script and closes its
port shell. There are no variables, pipes, redirects, or conditionals yet.

`man TOPIC` opens one manual entry in the `less` pager when that app is
installed. Use `q`, `Esc`, or the app-exit key to return to the shell. `man -k`
searches page names, aliases, summaries, keywords, and API contracts; `man
--list` shows every entry compiled into the current flavor. Optional topics are
omitted when their package is absent. The same generated registry supplies the
agent's `solaros_reference` tool, so local help and generated-code guidance do
not drift apart.

Bare `help` opens a foldable topic tree. Graphic display shells read the
selected topic in `reader`; text shells use `less`, both through the same
`man:TOPIC` source. On builds with Wi-Fi, PSRAM, and SD, `help update` shows
terminal-width-aware progress while downloading one `manual.zip` published for
the exact running firmware version. The catalog signature authenticates the
archive hash; after extraction every Markdown page is checked by size and
SHA-256 before activation. Firmware carries a setup and recovery guide and a
searchable topic directory; full guides and scripting API references require
the downloaded manual. `help reset` returns immediately to the setup and
recovery guide.

User aliases are stored in `/.shell/alias`, one per line:

```text
name command-or-app fixed-args...
```

Arguments typed after the alias are appended.
SolarOS reads the user file before the managed `/.shell/playground` aliases, so
a user alias with the same name takes precedence. Native commands and firmware
applications always take precedence over both alias files.
Tab completion expands the complete fixed alias target. For example,
`run playground run` completes installed application IDs after `run `.

The inbox is a persistent, producer-neutral message sink. Radio decoders,
background chat or mail jobs, and shell scripts publish messages with a source,
optional topic/sender/title, priority, timestamp, and body. New messages are
unread by default. The status bar shows an envelope and unread count; reading or
clearing messages durably updates that count. The newest 64 messages are kept in
PSRAM when available and mirrored by a fixed-size ring at
`/.inbox/messages.bin`; its compiled maximum is below 32 KB, so systems using
the 64 KB internal flash volume cannot grow the inbox without bound. Replayed
mail and chat notifications retain their existing read state. The browser shows
newest messages first; opening a message marks the shared entry read.

Email account settings are saved in NVS. Incoming mail uses `imaps://`.
Outgoing mail uses `smtps://` for implicit TLS or `smtp://` for mandatory
STARTTLS. Both verify the server certificate. Use a provider-specific app
password where available. The account setup commands are excluded from shell
history. `email sync` performs one synchronization. Use the `email-sync`
job for periodic polling.

## System And Diagnostics

| Command | Usage | Description |
| --- | --- | --- |
| `version` | `version` | Print the SolarOS version and firmware flavor. |
| `pkg` | `pkg` | Open the native-module package manager. |
| `pkg` | `pkg system` | Print compiled package groups and build units. |
| `pkg` | `pkg source` | Show the active native-module repository and whether it uses a built-in or custom signing key. |
| `pkg` | `pkg source <url> --key <public.pem>` | Select and trust a custom signed native-module repository. |
| `pkg` | `pkg source reset` | Restore the built-in repository and signing key. |
| `pkg` | `pkg available` | Verify the signed native-module catalog and print its compact module list. |
| `pkg` | `pkg installed` | List installed modules, versions, and compatibility with the current OS using the saved catalog. |
| `pkg` | `pkg install <module>` | Download, verify, validate, and atomically install a native module; Ctrl+C, Esc, or the app-exit key cancels. |
| `pkg` | `pkg update` | Refresh the signed catalog and list installed modules and versions available for upgrade. |
| `pkg` | `pkg upgrade [-y] [module]` | Preview and confirm upgrades from the saved catalog; optionally select one installed module or use `-y` to accept the plan. |
| `pkg` | `pkg remove <module>` | Remove an installed native module. |
| `pkg` | `pkg unload <module>` | Unload an unused library, stopped job, or detached driver while keeping its installed file. |
| `load` | `load <file.elf> [args...]` | Validate, relocate, run, and unload one native ELF module from storage. |
| `cc` | `cc [--help]`; `cc <source.c> [more.c ...] [-I directory] [-o output.elf]`; `cc build [cc.toml]`; `cc sdk list\|show HEADER\|export NEW_DIRECTORY` | Compile native C applications and browse SDK headers. Install with `pkg install cc` on ESP32-S3 boards with PSRAM or enable the `cc` group in custom firmware. Bare `cc` and `cc --help` display usage successfully. See [C development](c.md). |
| `board` | `board` | Print board ID, name, and capabilities. |
| `identity` | `identity [status]` | Show the configured user and hostname. |
| `identity` | `identity user <name>` | Save the SolarOS user and default SSH/SCP username in NVS. |
| `identity` | `identity hostname <name>` | Save the device hostname in NVS; reboot to update Wi-Fi. |
| `identity` | `identity password` | Set the device password using a masked confirmation prompt. |
| `identity` | `identity password clear` | Remove the device password. |
| `engine` | `engine [status\|reset]` | Print or reset generic engine utilization counters for CPU/SIMD-style backends and vector bulk operations. |
| `display` | `display [list]`; `display layouts`; `display test <target>`; `display mode <target> [mode]` | List targets and layouts, draw a test pattern, or change driver-specific display settings. |
| `display` | `display orientation <target> [0\|90\|180\|270]` | Show or change orientation for text, graphics and touch. Runtime only; does not change NVS. |
| `display` | `display scale <target> [1..4]` | Show or change runtime integer pixel scaling without changing NVS. |
| `display` | `display canvas <target> [default\|full\|x y width height]` | Query panel/canvas bounds or change the runtime layout rectangle. No persistence. |
| `display` | `display relax [<target> [seconds]]` | Run timed native black/white recovery cycles on supported EPDs, then restore the saved image and refresh mode. Without arguments, use the first supported display for 1 second. |
| `dlp` | `dlp serve <display> stream=<byte-stream>`; `dlp status`; `dlp stop <display>` | Receive DLP images on a named display through an exclusive duplex byte stream. See [DLP](apps.md#dlp). |
| `display` | `display join <name> --horizontal\|--vertical <target> <target> [target ...]`; `display unjoin <name>` | Join two to four physical targets into one logical display, or remove the join. |
| `display` | `display split <target> --horizontal\|--vertical <first> <second>`; `display unsplit <target>` | Split one physical target into two equal logical viewports, or remove the split. |
| `input` | `input [status\|keyboard\|touch\|mouse\|joystick\|dpad\|buttons\|gesture]` | List all input sources or filter them by semantic class. |
| `input` | `input test <source>` | Show event counters and the last key, pointer, axis, or gesture event accepted from one source. |
| `input` | `input calibrate <source> [set <min-x> <max-x> <min-y> <max-y> <width> <height>\|reset]` | Show, save, or reset coordinate calibration for an absolute-pointer source. |
| `input` | `input emit <key\|chord>` | Emit a local key tap, such as `RIGHT`, `ALT+RIGHT`, `ENTER`, or one literal character, through the normal input-focus path. |
| `input` | `input keymap [<source> [show\|load <path>\|reset]]` | List source mapping support, inspect a map, load a validated JSON file, or restore a registered source profile. See [source keymaps](input.keymap.md). |
| `gesture` | `gesture [status]` | List gesture-capable sensors and touchscreens, readiness, and the gesture kinds each source advertises. |
| `gesture` | `gesture bind source=<name\|*> gesture=<name> [direction=<name\|*>] [cooldown=<ms>] -- <command> [args...]` | Configure a volatile gesture-to-command rule for the `gestures` job. |
| `gesture` | `gesture bindings` | Show listener state and list volatile gesture bindings, trigger counts, queue drops, cooldowns, and commands. |
| `gesture` | `gesture unbind <id\|all>` | Remove one volatile gesture binding or all of them. |
| `screen-keyboard` | `screen-keyboard [status]`; `screen-keyboard show\|hide\|toggle`; `screen-keyboard mode full\|symbols` | Inspect or control the running `screen-keyboard` job. Touch or arrow keys select keys; Enter activates the selection. |
| `status` | `status [--brief\|--full]` | Print a system summary, including the last foreground-app exit code. Display shells under 32 columns default to the three-line clock, Wi-Fi, and battery summary. Use `--full` for the detailed report or `--brief` to select the short summary on any display shell. |
| `uptime` | `uptime` | Print elapsed time since boot. |
| `mem` | `mem [policy]` | Print heap and managed PSRAM status. Display shells under 48 columns show free SRAM, PSRAM, and DMA memory in three lines. Use `mem policy` for detailed heap status, allocation-class counters, guarded fallback limits, and the last tagged failure. |
| `mem` | `mem reclaim` | Ask registered owners to release rebuildable idle data, compact eligible buffers, and show recovered bytes and the largest free block before and after. |
| `mem` | `mem compact` | Compact unpinned movable buffers and show the largest free block before and after. Raw pointers, DMA and stacks stay fixed. |
| `mem` | `mem owners` | Show managed-region bytes, allocation counts, movable bytes and largest object by owner tag. Display shells under 56 columns show the byte count and tag on one line per owner. SDK-region totals remain in `mem policy`. |
| `top` | `top` | Print a one-shot cumulative FreeRTOS task snapshot. Use `ltop` for live interval CPU, memory, and stack monitoring. |
| `sleep` | `sleep` | Enter explicit light sleep. |
| `deepsleep` | `deepsleep` | Turn off the ESP32 radios and enter deep sleep. KEY, an armed RTC or scheduled timer, or RESET starts a fresh boot. |
| `shutdown` | `shutdown` | Stop apps and jobs, flush storage, and power down. Only the physical power/KEY button, RESET, or a power cycle starts a fresh boot. |
| `suspend` | `suspend` | Turn off the primary display and temporarily use the `lowpower` profile while services and jobs continue. Press KEY or a keyboard key to resume. |
| `power` | `power [status]` | Show the selected and effective profiles, suspend state, sleep policy, and wake statistics. |
| `power` | `power profile [performance\|balanced\|battery\|lowpower]` | Show or save the power profile. |
| `power` | `power idle [off\|seconds]` | Show or configure the display-shell idle light-sleep timeout. |
| `power` | `power key [short\|long] [action]` | Show or configure the dedicated KEY short- and long-press actions. |
| `power` | `power sleep` | Enter explicit light sleep from the display shell. Press KEY to wake. |
| `power` | `power suspend` | Turn off the primary display while services and jobs continue. Press KEY or a keyboard key to resume. |
| `rtc` | `rtc [status]` | Show the RTC provider, capabilities, interrupt wiring, and alarm/timer owners. Reports `unavailable` when no RTC is present. |
| `rtc` | `rtc alarm set HH:MM[:SS] [day=N] [weekday=N]` | Program the RTC hardware alarm, optionally matching a day or weekday. |
| `rtc` | `rtc alarm clear` | Clear the RTC hardware alarm owned by this command. |
| `rtc` | `rtc timer set <duration> [repeat]` | Program the RTC countdown timer. Durations use an `s`, `m`, `h`, or `d` suffix. |
| `rtc` | `rtc timer clear` | Clear the RTC countdown timer owned by this command. |
| `rtc` | `rtc pending` | Show pending RTC alarm and timer interrupts. |
| `rtc` | `rtc ack <alarm\|timer\|all>` | Acknowledge pending RTC interrupts. |
| `schedule` | `schedule`; `schedule list` | List persistent alarms and scheduled shell scripts. Entries show their enabled state, trigger, and action. |
| `schedule` | `schedule show <name>` | Show one entry, including its run and skip counters. |
| `schedule` | `schedule add <name> in <duration> <alarm\|run script>` | Add a one-shot monotonic schedule. Durations use an `s`, `m`, `h`, or `d` suffix. |
| `schedule` | `schedule add <name> every <duration> <alarm\|run script>` | Add a recurring monotonic interval schedule. |
| `schedule` | `schedule add <name> at YYYY-MM-DD HH:MM[:SS] <alarm\|run script>` | Add a one-shot schedule in configured local time. It waits for valid wall-clock time. |
| `schedule` | `schedule add <name> daily HH:MM[:SS] <alarm\|run script>` | Add a daily schedule in configured local time. |
| `schedule` | `schedule add <name> weekly <sun,mon,...> HH:MM[:SS] <alarm\|run script>` | Add a schedule for the selected local weekdays. |
| `schedule` | `schedule enable <name>`; `schedule disable <name>` | Enable or disable an entry without removing it. |
| `schedule` | `schedule remove <name>` | Remove an entry. |
| `schedule` | `schedule run <name>` | Run an entry immediately. Only one scheduled shell script can run at a time. |
| `schedule` | `schedule stop [name]` | Stop the active ringing alarm, optionally only when its name matches. |
| `setterm` | `setterm` | Display-shell settings: arrows select, PgUp/PgDn page, Enter edits, Esc exits. |
| `setterm` | `setterm cursor [block\|underscore] [blink\|steady]` | Save the global cursor style. Default: `block steady` on e-paper, `block blink` otherwise. |
| `setterm` | `setterm --display <target> [orientation\|scale\|font\|textsize\|statusbar] [value]` | Show or change a named display's profile; orientation and scale are persistent, other targeted settings are volatile. |
| `setterm` | `setterm scale [1..4]` | Set and save scaling for the current display, or `display0` from a port shell. |
| `setterm` | `setterm orientation [0\|90\|180\|270]` | Set and save orientation for the current display, or `display0` from a port shell. |
| `setterm` | `setterm font [mono\|compact\|load <pack>\|unload <pack>]`; `setterm textsize [5\|7\|8\|10\|12\|14\|16\|18\|20]` | Show or set the terminal font and text size, and load or unload a font pack for characters the built-in faces lack. |
| `setterm` | `setterm foreground [#RRGGBB]`; `setterm background [#RRGGBB]` | Show or set the persistent terminal and shared-graphics theme colors, including black or white on 1-bit displays. |
| `setterm` | `setterm statusbar [show\|hide]` | Show or hide the graphical shell status bar. |
| `setterm` | `setterm show_splash [default\|on\|off]` | Show or hide suspend, sleep, deep sleep, and power-off splashes. |
| `setterm` | `setterm brightness [0..100]` | Show or set display brightness. |
| `setterm` | `setterm backlight [0..100\|follow]` | Show or set auxiliary lighting, such as the keyboard backlight, independently or following display brightness. |
| `setterm` | `setterm profile [vt100\|ansi\|dumb]`; `setterm charset [utf8\|ascii]` | Configure escape sequences and TUI glyph output for the current port shell. |
| `setterm` | `setterm keyboard [<layout>[,<layout>...]]`; `setterm powerkey [short\|long] [action]` | Save keyboard layouts (`us`, `de`, `ua`, `fr`, `ro`, `pl`) and the dedicated KEY action. Ctrl+Space cycles layouts. |
| `setterm` | `setterm keyrate [off\|1..60 [delay-ms]]` | Show or set the shared keyboard and button repeat policy. |
| `setterm` | `setterm ble [default\|on\|off]` | Show or set the BLE preference for the next boot. |
| `setterm` | `setterm timezone [UTC\|UTC+/-offset\|Europe/Berlin\|POSIX-TZ]` | Show or set the timezone used for local time. |
| `setterm` | `setterm startup [auto\|flash\|sd]` | Show or select the volume containing `.shell/startup` for the next boot. |
| `setterm` | `setterm otaurl [url]` | Show or set the OTA metadata URL. |

Input completion lists every current source after `input test`, only absolute
pointer sources after `input calibrate`, common named keys after `input emit`,
`status` after an input class, and `set` or `reset` after a calibration source.
Gesture completion lists gesture-capable sources after `source=`, limits
`gesture=` values to the selected source's advertised gestures, and offers
`all` after `gesture unbind`.

### Native ELF modules

See [Native ELF modules](native-modules.md) for loading, installing,
updating, and removing native apps, jobs, drivers, and libraries.

### Power, RTC, schedules, and terminal settings

`power` usage:

```text
power status
power profile [performance|balanced|battery|lowpower]
power idle [off|seconds]
power key [short|long] [action]
power sleep
power suspend
```

Profiles:

| Profile | Behavior |
| --- | --- |
| `performance` | CPU fixed at 240 MHz, no automatic light sleep. This is the default. |
| `balanced` | CPU fixed at 160 MHz, no automatic light sleep. |
| `battery` | CPU fixed at 160 MHz with ESP-IDF automatic light sleep. |
| `lowpower` | CPU fixed at 80 MHz with automatic light sleep and display-shell idle sleep after 60 seconds. |

Suspend is different from explicit light sleep. It keeps the runtime, radios,
background jobs, Inbox notifications, and audio active while the primary
display is suspended. It temporarily uses the `lowpower` profile and prevents the
idle policy from entering explicit light sleep. Another press of KEY,
a new keypress from a built-in or attached keyboard, or a BLE keyboard reconnect
resumes the display and restores the selected profile. Releasing a held key or
automatic key repeat does not resume the display. `power status` shows
the selected profile, effective profile, and suspend state.

`power key` is an alias for the KEY settings exposed by `setterm powerkey`.
Without `short` or `long`, an action changes the short press for compatibility.

`deepsleep` is a standalone command. It turns off the ESP32 radios and enters
ESP32 deep sleep after configuring the same board wake input, compatible RTC interrupt, and
next scheduled timer wake sources used by explicit light sleep. KEY, an armed
RTC or scheduled timer, and RESET start a normal fresh boot; running jobs,
sessions, and RAM state are not restored. BLE and Wi-Fi are off and cannot wake
the device. This is not a hardware power-off: the board remains powered, and a
separate board power control must still be used to remove its supply.

On Pi0cket CL-32, the built-in keyboard resumes suspend and wakes light or
deep sleep through the companion controller's shared interrupt. USB-power and
charging changes can also wake the board. Release held keys before sleeping.
Keyboard-equipped boards allow up to three seconds for held keys and the wake
interrupt to settle; sleep is cancelled if the input remains active.

`suspend` shows the SolarOS splash with **Suspended**; `sleep` and `deepsleep`
show **Sleeping**. The splash replaces the current contents on every attached
display before the transition, including e-paper displays that retain their
image. Waking from suspend or light sleep restores the previous session.
The CL-32 reflective LCD turns off during suspend after presenting the splash
and restores the selected display power policy on resume. Unlike e-paper, it
cannot retain the image after its supply is removed.

`shutdown` works from display and port shells on every target. It stops new
app and job launches, closes sessions, stops background jobs and radios,
flushes and unmounts persistent storage, and shows **Powered off** before
power-down. Save unsaved documents before shutdown; closing an app does not
automatically save edits. RAMFS contents and running sessions are discarded.
Cleanup failures are reported and prevent power-down. Use RESET or cycle power
to restart after a cleanup failure.

Shutdown uses the board's declared hardware power-off provider when available:
the Pi0cket CL-32 controller, AXP2101 on Waveshare ESP32-S3-ePaper-3.97, and BQ25896
battery disconnect on T-LoRa-Pager. Xteink X4 Pro drops its peripheral latch;
T-Deck Plus and ThinkNode M9 turn off their shared display/peripheral rail.
Other targets enter ESP32 deep sleep. USB power can keep a board
alive after its battery is disconnected; deep sleep is the fallback in that
case. Shutdown disables RTC and scheduled timer wake. Pressing the physical
power/KEY button starts a normal fresh boot, with apps and jobs initialized
from saved settings. A target without a usable KEY wake pin needs RESET or a
power cycle. Shutdown never resumes the old session.

`rtc` is the low-level hardware interface. `rtc status` remains useful on
boards without RTC hardware and reports `unavailable` there.

```text
rtc status
rtc alarm set HH:MM[:SS] [day=N] [weekday=N]
rtc alarm clear
rtc timer set <duration> [repeat]
rtc timer clear
rtc pending
rtc ack <alarm|timer|all>
```

Direct alarm and timer controls are leased. If the scheduler or a script owns
the requested hardware slot, the command reports the owner instead of replacing
its wake-up configuration.

`schedule` stores named alarms and script jobs in the internal flash filesystem
at `.solar/schedule.bin`. Updates replace the file atomically. Durations accept
`s`, `m`, `h`, or `d`; dates and times use configured local time.

```text
schedule list
schedule show <name>
schedule add <name> in <duration> <alarm|run script>
schedule add <name> every <duration> <alarm|run script>
schedule add <name> at YYYY-MM-DD HH:MM[:SS] <alarm|run script>
schedule add <name> daily HH:MM[:SS] <alarm|run script>
schedule add <name> weekly <sun,mon,...> HH:MM[:SS] <alarm|run script>
schedule enable <name>
schedule disable <name>
schedule remove <name>
schedule run <name>
schedule stop [name]
```

Only one scheduled shell script runs at a time. A due script is skipped and its
skip counter increases if another scheduled script is still running. Scheduled
scripts run without a terminal, and attempts to launch foreground applications
are rejected. Calendar schedules wait for valid wall-clock time. Interval
schedules continue to work from monotonic uptime without an RTC.

During explicit light sleep, the nearest schedule is armed as an internal timer.
When a wired interrupt-capable RTC is available, the scheduler also programs its
calendar alarm when wall-clock time is valid and, for a monotonic schedule, its
countdown timer. The RTC GPIO is added to the wake sources. This lets countdowns
use the RTC even while wall-clock time is invalid. An RTC interrupt can wake
light sleep; it cannot turn on a board whose hardware power has been switched
off.

`setterm` usage:

```text
setterm
setterm --display <target> [orientation|scale|font|textsize|statusbar] [value]
setterm scale [1..4]
setterm orientation [0|90|180|270]
setterm font [mono|compact|load <pack>|unload <pack>]
setterm textsize [5|7|8|10|12|14|16|18|20]
setterm cursor [block|underscore] [blink|steady]
setterm foreground [#RRGGBB]
setterm background [#RRGGBB]
setterm statusbar [show|hide]
setterm show_splash [default|on|off]
setterm brightness [0..100]
setterm backlight [0..100|follow]
setterm profile [vt100|ansi|dumb]
setterm charset [utf8|ascii]
setterm keyboard [<layout>[,<layout>...]]
setterm powerkey [short|long] [default|off|enter|app-exit|sleep|suspend|deepsleep|shutdown|ble-pair]
setterm keyrate [off|1..60 [delay-ms]]
setterm ble [default|on|off]
setterm timezone [UTC|UTC+/-offset|Europe/Berlin|POSIX-TZ]
setterm startup [auto|flash|sd]
setterm otaurl [url]
```

`setterm cursor` saves the global local CLI/TUI style across reboots, overriding
each display's default: `block steady` on e-paper, `block blink` otherwise
(500 ms per phase). Omitting the mode preserves it. Typing or moving
makes the cursor visible. Blocks invert the cell to keep text readable. Apps can
hide the cursor. Graphical apps and external terminal clients keep their own
cursors.

`setterm backlight` controls all registered auxiliary lights. It accepts a
percentage from 0 to 100 (0 turns them off), or `follow` to track the primary
display's configured brightness. Independent brightness defaults to 50%; both
the numeric setting and follow mode are saved across reboots. Follow mode
requires display brightness control. The keyboard backlights on T-Deck Plus,
T-LoRa-Pager, ThinkNode M9, and Pi0cket CL-32 use this control. Unsupported hardware
reports `unsupported`. Suspend and explicit sleep temporarily turn auxiliary
lighting off; resume restores the selected setting. Shutdown also turns it off.
The Pi0cket CL-32 companion controller retains its keyboard-activity timeout and fade.
T-Deck Alt+B toggles the light for the current boot without typing a character
or saving changes across reboots. Suspend and light sleep preserve this on/off
choice. Toggling on from a configured level of zero uses 50%. The query shows
the configured brightness, including while the light is toggled off.

`backlight` is no longer an alias for display brightness. Scripts that used
`setterm backlight` for the screen must use `setterm brightness` instead.

`setterm keyrate` configures the shared repeat policy for BLE, PS/2, CardKB,
and the Pi0cket CL-32 keyboard, fixed board buttons, `gpio-keys`, and ADC D-pads.
Analog joysticks publish axes and do not generate key events.
The value is stored in NVS and is available on builds without BLE.

`setterm ble` selects the next-boot BLE preference. `default` clears the saved
override and follows the active board profile; `on` and `off` remain in effect
across firmware updates until changed. The current boot is unchanged.

`setterm timezone` accepts fixed offsets with the conventional UTC sign:
`UTC-8` is eight hours behind UTC and `UTC+5:30` is five hours and 30 minutes
ahead. Fixed offsets do not apply daylight-saving transitions. Other accepted
timezone expressions use POSIX TZ syntax and its POSIX sign convention.
SolarOS does not include the IANA timezone database; `Europe/Berlin` is a
built-in daylight-saving alias.

`setterm powerkey` shows both effective KEY actions. Configure the gestures
independently, or use the `powerkey short` and `powerkey long` rows in the
`setterm` TUI:

```text
setterm powerkey short enter
setterm powerkey long suspend
setterm powerkey long sleep
setterm powerkey long deepsleep
setterm powerkey long shutdown
setterm powerkey long ble-pair
setterm powerkey long default
```

The action choices are `default`, `off`, `enter`, `app-exit`, `sleep`, `suspend`,
`deepsleep`, `shutdown`, and `ble-pair`. `off` disables the awake action; it
does not cut power or disable KEY wake. `sleep` enters explicit light sleep. `suspend`
turns off the display while jobs and services continue. `deepsleep` enters deep
sleep and starts a fresh boot on wake. `shutdown` performs cleanup and powers
off where supported. `ble-pair` forgets the remembered BLE keyboard and starts
pairing when BLE is enabled for the current boot.

A hold is recognized after 1.2 seconds; sleep and shutdown begin after KEY is
released. Any KEY press resumes suspend or wakes sleep,
regardless of its duration. The wake press is consumed until release, so it
cannot also type Enter, start pairing, or put the device back to sleep.

`default` restores the board's mapping. T-Deck defaults to Enter for a tap and
suspend for a hold. Other boards retain their normal short-press mapping; holds
default to suspend on targets with a board-owned wired keyboard and BLE pairing
on targets without one. Connecting a BLE keyboard does not change these defaults.
Sticky defaults to light sleep for a tap and shutdown for a hold.
Valid saved choices take precedence over defaults, including older short-press
settings. Changes persist and apply immediately. `setterm powerkey sleep` remains
shorthand for `setterm powerkey short sleep`; `setterm key` is also accepted.

`setterm startup` selects the volume used for `.shell/startup` on the next boot.
The default `auto` setting prefers a mounted board-owned SD card and falls back
to flash when SD is unavailable. `flash` always selects internal flash, even
when an SD card is mounted. `sd` always selects SD and is rejected on boards
without SD support. Use `setterm startup` without a value to show the selected
source and currently resolved path.

`setterm keyboard us,ua` saves a list and boots in `us`. Ctrl+Space cycles
once per press without saving. The status bar shows `US`, `UA`, etc.
A single layout disables switching.

Select the Polish Programmer layout with `setterm keyboard pl`. Hold Right
Alt to type Polish letters in the shell, Edit, and Writer. Add Shift for
uppercase. To display those letters on the device, copy the repository's
`fonts/packs/latin-ext.sfp` to `fonts/latin-ext.sfp` on the default storage
volume and run `setterm font load latin-ext`. Use text size 8 or larger in Edit.

`setterm font load <pack>` loads `fonts/<pack>.sfp` from the default volume
and `unload` drops it. Text sizes 8 to 20 draw missing characters from a
loaded pack when it supplies the glyph. The set is saved and restored at boot. Without
PSRAM only faces that fit in 24 KB load. `setterm font` lists the packs.

`setterm profile` and `setterm charset` are runtime-only and apply to the
current port shell. From the display shell they print guidance to configure
them from a port shell. `profile` controls terminal escape sequences;
`charset` controls TUI glyph output. The default `utf8` mode uses Unicode box
drawing. Select `ascii` for DOS and other legacy serial terminals; TUI borders,
blocks, arrows, and punctuation are replaced with readable ASCII characters.
Terminal settings (`font`, `textsize`, and
`statusbar`) apply
to the current display and its app sessions. Settings on the primary display
are persistent; settings on secondary or virtual displays such as `web0` are
runtime-only. When no saved values exist, the font defaults to `compact` and
the text size defaults to `16`.

`setterm --display <target>` reads or changes the profile of
a named runtime display target, even when a TUI application rather than a shell
owns that display. When a display registers, its default font size and status
bar depend on the canvas size with its saved orientation and scale. The
`7x5` font is the default when the canvas is at most 128 pixels wide or
48 pixels high. The status bar starts hidden on canvases at most 32 pixels
high or narrower than 80 pixels. Saved global `setterm` preferences take
precedence. On narrow display shells the prompt shortens to `$ `. Use
`status --brief` for the clock, Wi-Fi, and battery when the status bar is hidden.

Orientation is relative to the
target's native panel rotation, so `0` keeps every display in its normal
mounting even when their drivers use different U8g2 rotations. Display-targeted
absolute pointer coordinates follow this logical orientation. Orientation and
scale are saved per display and restored after reboot. Other targeted changes
apply to current and future sessions until reboot or display removal. Without a setting,
the command prints the target's complete profile. For example:

```text
setterm --display oled0 statusbar hide
setterm --display oled0 textsize 10
```

`display orientation display0 90` rotates the shell, running graphical apps
and touch coordinates together. Shell output, history and unfinished input are
preserved. Both `display orientation` and `display scale` are runtime-only,
including changes made by gesture bindings. `setterm orientation`, `setterm scale`
and the settings TUI use the same display operations and save their values in NVS.

Every display has panel bounds and a canvas rectangle. Apps and terminal/TUI
layouts use the canvas size and an origin of `(0, 0)` at its top-left corner.
Drawing may extend beyond the canvas into the rest of the panel. Rectangular
panels default to a full-panel canvas; circular panels default to a centered
inscribed square.

`display canvas display0` reports both bounds. Set a rectangle with
`display canvas display0 60 60 291 291`; its position and size are measured in
the current oriented/scaled panel coordinates. `display canvas display0 full`
uses the entire panel, and `display canvas display0 default` restores the panel
default. Changes are rejected while graphics or an overlay claims the target.
Canvas settings disappear at reboot or display removal and never write NVS.

`display scale display0` shows the display's integer pixel scale. Values `1` through
`4` apply to the entire display canvas, including text, graphics, icons and
spacing. The default is `1`, except Sticky's primary display defaults to `2`
on both controller revisions. Saved per-display settings take precedence.
On an 800x480 panel, scale `2` gives applications
a 400x240 logical canvas, with each pixel enlarged to a 2x2 block. Scale `3`
uses a 266x160 canvas; unused edge pixels do not add logical drawing space.
Touch coordinates follow the same scale and orientation.

Use `setterm scale 2` or `setterm --display display0 scale 2` to save scale
for that display name. `display scale display0 2` changes only the current runtime. Close graphical applications, dismiss
display overlays, and remove layouts using that target before changing scale.
Text and graphical applications
opened afterward use the new logical dimensions. Use `display scale display0 1` to
return to native resolution. External VT100 terminal geometry is unchanged.

Text sizes `5`, `7`, and `8` select fixed bitmap faces for both font families.
They use the same upright glyphs for regular, bold, and italic text.

| Text size | Cell width × height | Glyph coverage |
| --- | --- | --- |
| `5` (alias `5x3`) | 4×5 pixels | Printable ASCII |
| `7` (alias `7x5`) | 5×7 pixels | Latin-1 |
| `8` | 6×8 pixels | Latin-1 and font packs |

On a 240×64 display, hiding the status bar gives 38 columns and eight rows:

```text
setterm --display lcd1 textsize 8
setterm --display lcd1 statusbar hide
```

`foreground` and `background` select the persistent display theme colors.
They color terminal scanout and semantic GUI elements,
including text, backgrounds, borders, and intermediate shades. Explicit RGB
image, canvas, and script colors remain literal. Use six hexadecimal digits,
for example `setterm foreground '#d8e8ff'` and `setterm background '#102030'`;
the leading `#` can be omitted. The defaults are `#000000` and `#ffffff`.
On a 1-bit display, each color is rounded to black or white. If both round to
the same shade, the foreground uses the opposite shade to keep text readable.
For white text on a black screen, set `setterm background 0x000000` and
`setterm foreground 0xffffff`. These theme settings are also available from a
port shell.

`setterm statusbar hide` removes the top status bar from graphical shell
sessions and gives its space to the terminal. `show` restores it. The default is
`show` when no value is stored in NVS.

`setterm show_splash` shows the effective setting for the suspend, light sleep,
deep sleep, and power-off splashes. Use `on` or `off` to save a preference that
applies immediately and persists across reboots. `default` restores `on` for
boards with a built-in e-paper display and `off` for other boards. The boot
splash always appears on the built-in display.

On BLE-capable builds, the status bar has a separate Bluetooth symbol: plain
means enabled for the current boot, slashed means disabled, and a small search
marker means scanning. The keyboard symbol shows only availability: plain when
at least one keyboard is available, slashed otherwise, regardless of transport.
Compact displays omit icons that do not fit before the clock and unread count.

## Apps And Jobs

| Command | Usage | Description |
| --- | --- | --- |
| `apps` | `apps` | List registered foreground apps compiled into the firmware. |
| `agent` | `agent [--tts] [new\|ask [--image SOURCE] PROMPT...]` | Text/image questions and speech. [Guide](agent.md). |
| `agent` | `agent list`; `agent resume SLOT`; `agent delete SLOT` | List, restore, or delete durable local conversation slots. |
| `agent` | `agent status`; `agent tools` | Inspect provider state, request statistics, typed tools, risk, and policy. |
| `agent` | `agent config endpoint\|model\|key\|reasoning\|tools\|max-tools VALUE` | Configure the provider and tool policy. |
| `agent` | `agent script python\|lua (-c SOURCE \| FILE) [ARGS...]` | Run a bounded script through the agent execution path. |
| `agent` | `agent forget` | Erase the saved agent configuration. |
| `jobs` | `jobs` | List registered jobs and their state. |
| `job` | `job status [name]` | Show one job or all jobs. |
| `job` | `job start <name> [args...]` | Start or restart a job. |
| `job` | `job stop <name>` | Stop a job. |
| `session` | `session list` | List display sessions, port shells, and retained port-owned application sessions with their owner. |
| `session` | `session create shell <port> [--term auto\|vt100\|ansi\|dumb] [--charset utf8\|ascii] [--size COLSxROWS]` | Start a shell session on a byte-stream port. |
| `session` | `session create shell <display-target>` | Attach a shell session to a ready display target such as `lcd0`. |
| `session` | `session create <app> <display-target> [args...]` | Start a foreground application as the active session on a named display. |
| `session` | `session focus [display-target]` | Show or assign the display that receives BLE keyboard and local board-control input. |
| `session` | `session fg [id]` or `session switch [id]` | Resume a display session or a port-owned app on its owning terminal. Without an ID, restore the calling port's last suspended app. |
| `session` | `session close <id>` | Close a display app, display shell, port-owned app, or port shell session. |
| `session` | `session send <id> <command> [args...]` | Run a command on an active display-shell session. The target must be at an empty prompt. |
| `session` | `session background` | Explain the foreground/background controls. |

Port shells default to `--term auto`. Auto mode sends a terminal Device
Attributes probe; a recognizable response enables VT100-style cursor controls
and a size probe, while no response falls back to a dumb line-oriented shell.
The dumb profile can run line-oriented shell commands, but cursor-addressable
TUI applications cannot run on it and report
`<app>: can't run on a dumb terminal`.
Use `--term vt100` or `--term ansi` to force escape-sequence output,
`--term dumb` for plain text, and `--size COLSxROWS` to set the terminal
dimensions without probing. Character encoding is independent of that profile:
port shells default to `--charset utf8`; use `--charset ascii` when a legacy
terminal displays Unicode TUI glyphs as unrelated code-page characters.

Closing a port shell releases its worker stack, including the worker reserved
for a board's default boot console. Reopening a shell allocates a new worker.
If the port still fails to close after an automatic retry, `session list`
shows `close err` and the driver's error. Run `session close <id>` to retry
releasing that port after the driver can close it.

`jobs` prints a compact table that fits the built-in display terminal:

```text
NAME         STATE    STACK KIND        EVT  TICKS RES
batmon       running      - background  tick    17   1
log          stopped   6144 background  tick     0   0
```

Columns:

| Column | Meaning |
| --- | --- |
| `NAME` | Job registry name. |
| `STATE` | `stopped`, `waiting`, `running`, or `failed`. A waiting launch retries automatically. |
| `STACK` | Declared worker-stack admission requirement in bytes; `-` means no dedicated stack is declared. Dynamic allocations are not included. |
| `KIND` | Job kind. Current registry jobs are background workers. |
| `EVT` | `tick` if the job receives periodic tick events, otherwise `-`. |
| `TICKS` | Number of dispatched tick events while running. |
| `RES` | Number of resources currently recorded for the job. |

Use `job status <name>` for the job summary, owner string, last error, effective
worker-stack placement, tick interval/deadline, last and maximum handler time,
deadline-miss count, and resource details. Running rows are bold. A `waiting`
job has retained its launch request until the stack can be admitted while
preserving the internal-memory reserve; a `failed` job completed a start attempt
with an error. `sessions` prints the same timing telemetry for display and
port sessions as one row per session in `ID TITLE APP STATE TIME` order. In the
`TIME` column, the first pair is `interval/deadline` in milliseconds, the second
is `last/max` in microseconds, `n` is the dispatch count, and `!` is the deadline
miss count. Job timing detail uses the same values with explicit labels.
Job-owned resources use owner strings such as `job:log`; port
conflicts are reported as readable messages such as `job log owns cdc0`.

Common job examples:

```text
session create shell cdc0
session create shell uart0 --term ansi --charset ascii --size 80x25
session create shell lcd0
session create files display0
session focus display0
job start log cdc0
job start log file /.shell/log info
job start bridge cdc0 uart0
job start bridge uart0 link0 broadcast
link stream create link0 vser0 0x12345678
job start bridge cdc0 vser0
job start gpio-keys gpio17:UP gpio2:ENTER
job start gpio-keys --config /flash/gpio-keys.conf
job start graffiti
job start gestures
job start httpd /www
job start meshcore-ble 68:ee:8f:69:5f:35 public 123456
job start displayd [display-target]   # display0 by default, web0 when headless
job start cam-webd [<width>x<height>|qvga|vga] [fps] [auth=none|required]
job start rtspd [video=<stream>|none] [audio=<stream>|none] [size=<width>x<height>|qvga|vga] [fps=0..30] [port=<port>]
job start ntp-sync once
job start batmon 60
job start slip uart0 115200
job start pppd uart0 baud=115200
job stop log
```

Only one instance of each built-in job name is active at a time. Starting the
same job again stops the previous instance and starts it with the new arguments.

## Filesystems And Storage

| Command | Usage | Description |
| --- | --- | --- |
| `disk` | `disk [status]` | Show persistent-storage status. |
| `disk` | `disk lsblk` | List internal flash and detected removable block devices and partitions. |
| `disk` | `disk mount [flash\|sd0pN] [mount]` | Mount the default volume or an explicit persistent volume. |
| `disk` | `disk mount <image.img> <mount> [partition]` | Mount a raw FAT image; select an MBR primary partition from 1 to 4 if needed. |
| `disk` | `disk create <image.img> <MiB>` | Create a new MBR/FAT hard-disk image without overwriting an existing file. |
| `disk` | `disk umount [flash\|sd0pN\|imgN\|mount]` | Unmount the default volume or an explicit volume/image/mount point. |
| `disk` | `disk format <flash\|sd0\|sd0pN> --force` | Create a FAT filesystem, permanently erasing the unmounted target. |
| `ramfs` | `ramfs [status]` | List PSRAM-backed volatile filesystem mounts. |
| `ramfs` | `ramfs mount /path size` | Mount a volatile filesystem that reserves PSRAM, such as `ramfs mount / 1m`. |
| `ramfs` | `ramfs unmount /path` | Unmount a ramfs mount. |
| `df` | `df` | Show free space on mounted storage volumes. Display shells under 50 columns show the mount path, free space, and total space on separate lines. |
| `cd` | `cd [path]` | Change current shell directory. |
| `ls` | `ls [-alh] [path\|pattern]` | List names in columns sized to the terminal. Use `-l` for one entry per line with sizes, `-a` to include hidden files, or `-h` for the detailed list with human-readable sizes. |
| `tree` | `tree [-adfi] [-L level] [--dirsfirst] [--noreport] [--charset ASCII\|UTF-8] [directory ...]` | Print sorted directory contents as a tree, followed by directory and file counts. With no directory given, start in the current directory. |
| `cat` | `cat <path\|pattern>` | Print a small text file. |
| `mkdir` | `mkdir <path> [path...]` | Create directories. |
| `rm` | `rm [-f\|-rf] <path\|pattern> [path\|pattern...]` | Remove files. `-f` allows directories; `-rf` removes directories recursively. |
| `mv` | `mv <source\|pattern> <dest>` | Rename or move a file or matched set. |
| `cp` | `cp [-r] [--] <source\|pattern> <dest>` | Copy a file or matched set. Use `-r` to copy directories, including nested files and empty subdirectories. |
| `zip` | `zip [-0] <archive.zip> <path\|pattern> [path\|pattern...]` | Create a ZIP archive and print each entry as packing begins. `-0` stores without compression. |
| `unzip` | `unzip [-l] <archive.zip> [dest]` | Extract a ZIP archive and print each entry as extraction begins. Use `-l` to list the archive contents. |

Examples:

```text
ls -lah /.ssh
tree -L 2 /photos
tree -ad --dirsfirst /backup
cp *.txt /backup
cp -r /photos /backup
rm -rf /tmp/old
disk mount sd0p2 /mnt
ramfs mount /tmp 1m
ramfs mount / 4m
ramfs unmount /tmp
zip /books/archive.zip /books/*.txt
unzip -l /books/archive.zip
```

If `/backup` exists as a directory, `cp -r /photos /backup` copies into
`/backup/photos`. If `/backup` does not exist, it becomes the copy of `/photos`.
When a pattern matches several sources, use an existing directory as the
destination. Ctrl+C or the app-exit key stops a recursive copy. Completed files
and directories stay at the destination.

For `tree`, use `-a` to include hidden entries, `-d` for directories only,
and `-L` to limit the depth. Use `-f` to print paths and `-i` to omit the
branch markers. `--noreport` hides the counts. ASCII terminals use ASCII
branches by default.

## Streams, Logs, Ports, And Transfers

`stream write` accepts up to eight distinct scalar stream/value pairs. Without
`--rate` it writes each value once. With `--rate 1..100`, it keeps the writers
open and publishes all values each cycle until Ctrl+C, a disconnect, or an error.
`--duration` limits publishing to 0.001..86400 seconds and requires `--rate`.
All values are validated and all streams opened before the first sample is
written. Writes within a cycle are sequential, not an atomic transaction;
a runtime failure can leave a partially written cycle. Missed periods are
skipped rather than replayed. Timing is best effort. On exit, writers close
without sending an extra value; each receiver applies its own hold or timeout
policy.

| Command | Usage | Description |
| --- | --- | --- |
| `stream` | `stream` or `stream list` | List dynamic typed stream endpoints. |
| `stream` | `stream status <id>` | Show type, direction, provider, format, owner, counters, and any declared scalar command range. |
| `stream` | `stream echo <source> [--once] [--rate 1..100]` | Print scalar samples with acquisition time, age and native unit, or byte/event source CSV records. IMU records contain one timestamp and all axes. Default display rate is 10 Hz; Ctrl+C stops. |
| `stream` | `stream write <scalar-sink> <value> [<scalar-sink> <value> ...] [--rate 1..100] [--duration seconds]` | Publish native float32 scalar values once or periodically. Values outside a declared command range are rejected with the stream ID, value, allowed range, and unit. Ctrl+C ends periodic publishing. |
| `stream` | `stream tcp listen <name> <port>` | Register an exclusive duplex byte stream backed by a raw TCP listener. Requires TCP byte-stream support. |
| `stream` | `stream tcp connect <name> <host> <port>` | Register an exclusive duplex byte stream for an outbound TCP connection. |
| `stream` | `stream tcp remove <name>` | Remove an unclaimed TCP listener or outbound stream. |
| `stream` | `stream ble listen <name>` | Register an exclusive duplex BLE L2CAP CoC stream. Advertises when claimed. Requires BLE byte-stream support. |
| `stream` | `stream ble connect <name> <address> <public\|random\|rpa_public\|rpa_random>` | Register an outbound CoC stream. Connects when claimed. Use the address and type reported by `ble scan`. |
| `stream` | `stream ble status <name>` | Show connection state, negotiated SDU sizes, queued bytes, and connection interval. |
| `stream` | `stream ble remove <name>` | Remove an unclaimed BLE stream. |
| `model` | `model backend`; `model list`; `model info <handle>` | Inspect engine, model inventories across backends, or a resident handle. |
| `model` | `model load <file.espdl\|file.cact> [timeout_ms]`; `model bundle <bundle.json> [timeout_ms]` | Load a resident raw model through its provider or a checked model bundle from storage. |
| `stt` | `stt status`; `stt transcribe <file.wav> [--model HANDLE] [--language LANG]`; `stt listen [--duration SEC] [--input STREAM] [--model HANDLE] [--language LANG]` | Transcribe WAV audio or a bounded microphone capture using a loaded transcription-capable model. Select the sole speech model automatically or specify its handle. |
| `model` | `model mode <handle> <single\|auto\|dual>` | Select execution mode without reloading the model. |
| `model` | `model unload <handle\|all>` | Explicitly unload models; active operations and retained model references report busy. |
| `model` | `model slots <processor> <source>`; `model select <processor> <source> <slot>` | List accelerator inventory or select a slot. |
| `model` | `model upload <processor> <source> <bundle.json> <slot> [--replace]` | Start the model-upload background job; inspect or cancel with job status/stop model-upload. |
| `pipeline` | `pipeline list`; `pipeline status <id>` | Inspect native processing jobs, errors and timings. |
| `pipeline` | `pipeline info <processor> [source] [query]` | Query processor capabilities and models; source defaults to camera0. |
| `pipeline` | `pipeline start qr <source> [limit] [interval_ms]` | Decode QR codes from files, streams or JPEG RTSP. |
| `pipeline` | `pipeline start model <source> <model> [limit] [interval_ms]` | Process images with a retained resident bundle. |
| `pipeline` | `pipeline start himax <camera-id> [limit] [interval_ms]` | Capture and infer with the current HX6538 model through its optional provider. |
| `pipeline` | `pipeline result <id>` | Read the latest JSON result. |
| `pipeline` | `pipeline stop <id>`; `pipeline destroy <id>` | Join and release workers; stop keeps the latest result, destroy removes it. |
| `daq` | `daq help` | Print DAQ usage. |
| `daq` | `daq status` | Show DAQ job status. |
| `daq` | `daq streams` | List stream IDs. |
| `daq` | `daq start <file.csv> <stream...> [--rate seconds\|--rate-ms ms]`; `daq start <stream...> <file.csv> [--rate seconds\|--rate-ms ms]` | Start periodic CSV capture from one or more streams. |
| `daq` | `daq start <file.csv> <stream> --changes [--append\|--replace]` | Capture a scalar or event stream only when its value changes. |
| `daq` | `daq start <file.bin> <byte-or-audio-stream> --raw [--rate-ms ms]` | Capture one byte or PCM audio stream without CSV framing. |
| `daq` | `daq stop` | Stop the active data-acquisition job. |
| `log` | `log status` | Show runtime log ring status. |
| `log` | `log show [count]` | Print recent SolarOS log entries. |
| `log` | `log follow [error\|warn\|info\|debug]` | Follow logs in the current shell. |
| `log` | `log clear` | Clear the runtime log ring. |
| `log` | `log level [error\|warn\|info\|debug]` | Show or change runtime log level. |
| `log` | `log sink cdc [on\|off]` | Enable or disable CDC mirroring of SolarOS logs. |
| `port` | `port list` | List byte-stream ports. |
| `port` | `port status <name>` | Show port capabilities and owner. |
| `xfer` | `xfer protocols` | List supported and reserved transfer protocols. |
| `xfer` | `xfer send <port> <file> --raw [-d ms]` | Send a file as raw bytes, optionally delaying between chunks. |
| `xfer` | `xfer recv <port> <file> --raw [--append\|--replace] [--idle-ms ms]` | Receive raw bytes until the idle timeout and append or replace the destination. |
| `xfer` | `xfer send <port> <file> --zmodem` | Send a file with ZMODEM. |
| `xfer` | `xfer recv <port> <file> --zmodem [--append\|--replace]` | Receive a file with ZMODEM and append or replace the destination. |

TCP byte streams:

```text
stream tcp listen tcp0 7777
stream status tcp0
stream tcp remove tcp0
```

The optional TCP byte-stream package is included in the full flavor. It supports
up to four IPv4 TCP endpoints. Listeners bind to all network interfaces;
`stream tcp connect <name> <host> <port>` configures an outbound endpoint.
Hostnames resolve when the endpoint is registered; recreate it to resolve again.
The outbound socket connects lazily when a consumer first performs I/O. Each exposes one
exclusive duplex byte stream and port, without Telnet negotiation or newline
translation. TCP connections are unencrypted and unauthenticated; use a trusted
network. Endpoints are runtime settings and are not saved across reboot.

Start the stream consumer before connecting the client. I/O is nonblocking;
partial writes and backpressure are preserved. A disconnected peer causes an
I/O error for the current owner. Release and reopen the stream before attaching
a new peer; a new connection never continues the old owner's protocol session.
One client can wait for the next owner while another is being served; further
connection attempts are not answered until that place is free. A waiting client
that resets its connection is passed over, and so is one that closes without
sending anything when the owner reads first. An owner that writes first may
still get an I/O error from it. A client that closes only its sending side can
still receive. If a client sent data and then closed, the next owner still reads
that data. Removing the endpoint drops waiting clients.

### BLE byte streams

The `service.ble-stream` package provides native BLE L2CAP Connection-Oriented
Channels (CoC). Up to four runtime endpoint configurations share at most two
active channels, subject to the host's connection budget. The OS reserves a
connection for its BLE keyboard. Configuration does not connect or advertise;
claiming the stream starts the connection, and releasing it closes the owned
BLE session and frees its data buffers. Endpoints remain until removed or
rebooted.

```text
stream ble listen ble0
dlp serve display0 stream=ble0
stream ble status ble0
```

On another device, run `ble scan`, then configure the discovered address and
type (`public`, `random`, `rpa_public`, or `rpa_random`):

```text
stream ble connect ble0 aa:bb:cc:dd:ee:ff public
expansion attach stream-dlp remote stream=ble0
```

The listener advertises `SolarOS <stream-name>` using the shared generic BLE
peripheral lease. Only one listener can be claimed at a time; it cannot run
alongside another generic GATT server or the HID peripheral role. The keyboard
input client can remain connected. Central/peripheral roles do not determine
which device sends data or serves a display.

Streams carry exact bytes in both directions, with no line conversion or Link
framing. Reads and writes are nonblocking after connection setup; a full transmit
queue returns a partial write. A paused reader withholds channel credits instead
of dropping data. The receiver and transmitter each have a bounded 4096-byte
queue per channel. CoC SDU boundaries are hidden from consumers.
Output queued before a peer connects stays with the current claim, allowing a
listening shell to send its initial banner when the central arrives. The receive MTU
fits one CoC PDU, so short SDUs cannot leave outstanding credits
without a receive buffer. `stream ble status` shows negotiated sizes and queues.

A disconnect fails the current claim. Release and reopen to create a fresh
connection; bytes from separate connections are never joined. DLP serving and
the `stream-dlp` driver handle this through their existing reconnect paths.
Open may wait for GAP/GATT connection setup. A central checks the SolarOS stream
service and version descriptor before opening PSM `0x0080`. This is native CoC,
not the GATT UART profile used by BLE serial applications. Streams currently
accept open connections and do not impose pairing, bonding, or peer authorization.

After releasing the consumer:

```text
stream ble remove ble0
```
Closing the stream closes its peer; the endpoint remains registered until
removed. An outbound endpoint attempts a new connection when reopened and used. Remove refuses a stream that is still claimed. Connected peers request
low-latency Wi-Fi and release that request when the connection closes.

DAQ usage:

```text
daq start <file.csv> <stream...> [--rate seconds|--rate-ms ms]
daq start <stream...> <file.csv> [--rate seconds|--rate-ms ms]
daq start <file.csv> <stream> --changes [--append|--replace]
daq start <file.bin> <byte-or-audio-stream> --raw [--rate-ms ms]
daq stop
```

DAQ examples:

```text
daq start /logs/env.csv temperature humidity battery --rate 60
daq start /logs/key.csv gpio17 --changes
daq start /logs/uart0.bin uart0 --raw --rate-ms 25
daq start /logs/microphones.pcm audio0.capture --raw
```

`daq` CSV rows include `uptime_ms`, and include UTC `time_ms` when wall-clock time is
trusted. Raw mode accepts one byte or audio source and writes its data directly
without CSV framing. Audio uses the native PCM format reported by `stream
status`; `arecord` writes the same input as a WAV file. `recorder` adds
interactive stream and WAV-format selection, no-file live input monitoring,
hardware input gain when the selected device supports it, visualization,
pause, and playback.

Streams are runtime-registered endpoints, similar to services and displays.
Providers can add or remove scalar sensor, event, byte, and PCM audio streams.
Direction is `source`, `sink`, or `duplex`; sharing and current ownership are
reported by `stream status`. Board audio devices currently publish
`audio0.capture` and/or `audio0.playback`. Microphone level compatibility
streams remain available as `mic0` and `mic1` where the board has two input
channels.

Transfer usage:

```text
xfer protocols
xfer send <port> <file> --raw [-d ms]
xfer recv <port> <file> --raw [--append|--replace] [--idle-ms ms]
xfer send <port> <file> --zmodem
xfer recv <port> <file> --zmodem [--append|--replace]
```

`raw` and `zmodem` are supported. `kermit` is reserved but not implemented.

## Networking

| Command | Usage | Description |
| --- | --- | --- |
| `network` | `network` | Open the two-tab network TUI. Status shows interfaces and routes; Settings changes persistent interface priority and client routing. |
| `network` | `network status` | Show network interfaces, route selection, VPN routes, and router state as text. |
| `network` | `network interfaces` | List route-capable interfaces, addresses, priorities, and the local downstream interface. |
| `network` | `network routes` | Show the default route, automatic base path, and active WireGuard routes. |
| `network router` | `network router [status\|on\|off]` | Route Wi-Fi AP clients through the SolarOS route table using IPv4 forwarding and NAT. |
| `wifi` | `wifi` | Open the Wi-Fi display TUI when launched from the display shell. |
| `wifi` | `wifi status` | Show station/AP/NAT state and the current/next boot setting. |
| `wifi` | `wifi enable` | Save Wi-Fi enabled for the next boot. The current boot is unchanged. |
| `wifi` | `wifi disable` | Save Wi-Fi disabled for the next boot. The current boot is unchanged. |
| `wifi` | `wifi on` | Start Wi-Fi station mode and connect to remembered networks. |
| `wifi` | `wifi off` | Stop station/AP networking; an active ESP-NOW lease retains the radio. |
| `wifi` | `wifi scan` | Scan access points. |
| `wifi` | `wifi connect [ssid [password]]` | Connect and save/update a station profile. |
| `wifi` | `wifi disconnect` | Disconnect station mode. |
| `wifi` | `wifi known` | List remembered station profiles. |
| `wifi` | `wifi forget [ssid\|all]` | Remove one or all remembered station profiles. |
| `wifi` | `wifi reconnect [on [attempts]\|off]` | Show or save automatic reconnection and its limit of attempts, 0 to 255. 0 means no limit. The default is on with 15 attempts. |
| `wifi repeater` | `wifi repeater` | Show L2 IPv4 repeater state, upstream, downstream, learned clients, and forwarding counters. |
| `wifi repeater` | `wifi repeater on` | Repeat the current or preferred saved network with the same SSID and password on the same IPv4 subnet. |
| `wifi repeater` | `wifi repeater off` | Stop L2 forwarding and the downstream AP while retaining the upstream station. |
| `wifi ap` | `wifi ap [status]` | Show SoftAP status. |
| `wifi ap` | `wifi ap on [ssid [password [open\|wpa\|wpa2\|wpa/wpa2]]]` | Start and save SoftAP settings. |
| `wifi ap` | `wifi ap off` | Stop SoftAP. |
| `wifi nat` | `wifi nat [status\|on\|off]` | Advanced control for IPv4 NAT on the SoftAP interface. Prefer `network router`. |
| `wireguard` | `wireguard [status]` | Show profile, tunnel, selected underlay, route, peer, DNS, and kill-switch state without printing key material. |
| `wireguard` | `wireguard import <file>` | Validate one standard WireGuard client profile and save it in NVS. The source file is not removed. |
| `wireguard` | `wireguard forget` | Logically remove the saved profile from NVS. Bring the tunnel down first. |
| `wireguard` | `wireguard up [fail-open\|fail-closed]` | Request the tunnel and reconnect it when the preferred network underlay changes. The default is fail-closed for a full tunnel and fail-open for a split tunnel. A configured `DNS` address becomes the system resolver when the peer is up or the tunnel is enforcing fail-closed policy. Include the DNS address in `AllowedIPs` to route its queries through a split tunnel. |
| `wireguard` | `wireguard down` | Stop the tunnel, remove its routes, restore DNS, and disable its kill switch. |
| `ble` | `ble [status]` | Show BLE keyboard state and the current/next boot setting. |
| `ble` | `ble enable` | Save BLE enabled for the next boot. The current boot is unchanged. |
| `ble` | `ble disable` | Save BLE disabled for the next boot. The current boot is unchanged. |
| `ble` | `ble default` | Clear the saved override and use the board default on the next boot. |
| `ble` | `ble keepalive [on\|off]` | Show or save the best-effort BLE keyboard keepalive setting. |
| `ble` | `ble scan` | Scan nearby BLE devices. |
| `ble` | `ble pair` | Forget the remembered keyboard and its bond, then pair a replacement. Pairing progress and any required code appear on the display and in the invoking port shell. |
| `ble` | `ble forget` | Erase the remembered keyboard, its BLE bond, and its cached GATT service database. |
| `ble gatt` | `ble gatt status` | Show the generic GATT connection state and discovered-service count. |
| `ble gatt` | `ble gatt connect <aa:bb:cc:dd:ee:ff> <public\|random\|rpa_public\|rpa_random>` | Connect to a BLE peripheral by address and address type. |
| `ble gatt` | `ble gatt pair <six-digit-pin>` | Secure and bond the connected GATT peripheral with its six-digit PIN. |
| `ble gatt` | `ble gatt disconnect` | Request disconnect of the shell's GATT session and cancel its pending operation. |
| `ble gatt` | `ble gatt services` | List discovered services and their indexes and handle ranges. |
| `ble gatt` | `ble gatt chars <service-index>` | List the characteristics discovered for one service. |
| `ble gatt` | `ble gatt read <handle>` | Read a characteristic or descriptor by handle. |
| `ble gatt` | `ble gatt write <handle> <hex...>` | Write hexadecimal bytes and request a response. |
| `ble gatt` | `ble gatt write-nr <handle> <hex...>` | Write hexadecimal bytes without requesting a response. |
| `mqtt` | `mqtt status` | Show broker, authentication, connection, traffic, queue, and error status without revealing the password. |
| `mqtt` | `mqtt connect [mqtt[s]://host[:port] [username [password]]]` | Connect to a broker and save supplied connection settings; omit them to reuse saved settings. |
| `mqtt` | `mqtt disconnect` | Disconnect and stop the MQTT client. |
| `mqtt` | `mqtt publish <topic> <payload> [qos] [retain]` | Publish a message with optional QoS 0–2 and retain flag. |
| `mqtt` | `mqtt subscribe <topic> [qos]` | Subscribe and print received messages until app-exit or `q`. |
| `ping` | `ping <host> [count]` | Send ICMP echo requests. Without count, ping runs until Esc, Ctrl+C, or app-exit. |
| `netscan` | `netscan <host\|range> [ports]` | Scan TCP ports on one host or a capped IPv4 range. |
| `ntp` | `ntp [server]` | Sync the wall clock from NTP (default server `pool.ntp.org`). Waits up to 40 s, so lwIP can retry one lost packet, then prints `ntp: sync timed out`. |

Wi-Fi is enabled by default when no saved setting exists, including after `nvs
clear`. `wifi on` and `wifi off` control the radio in the current boot. The
`wifi enable` and `wifi disable` settings take effect only after a reboot.
Disabling Wi-Fi does not erase saved station, access-point, or NAT settings.

When starting a saved connection in station mode, `wifi on` and `wifi connect`
without arguments connect directly if there is one saved network. With several
saved networks, they scan in the background and select the visible saved SSID
with the strongest signal. The preferred profile breaks ties and is used when
the scan finds no saved SSID. `wifi connect <ssid>` selects a specific network.

If a working station connection drops, SolarOS reconnects to the same network by
itself, waiting 1 second at first and up to 60 seconds between attempts. After
15 failed attempts, about ten minutes of waiting, it gives up until the device
wakes from sleep or you run `wifi connect`. A successful connection resets the
count. `wifi reconnect on <attempts>` changes the limit and `wifi reconnect off`
turns this off; both are saved and apply at once. Repeater mode always
reconnects, and waking from sleep always tries to restore the connection.

SolarOS also stops trying after `wifi disconnect`, `wifi off`, or forgetting the
network. A network that has not worked since it was selected is not retried,
because its password may be wrong.

WireGuard accepts one IPv4 interface address, one peer, one optional numeric
IPv4 DNS server, and at most eight IPv4 `AllowedIPs` prefixes. IPv6 addresses,
multiple peers, interface hooks, and configuration keys outside the documented
client subset are rejected. Use `wireguard down` before importing a replacement
profile or using `wireguard forget`. See [WireGuard VPN client](network.md#wireguard)
for routing, secret, and disconnect behavior.

When no saved preference exists, including after `nvs clear`, BLE follows the
board default. Most boards enable it; TTGO VGA32 v1.4 disables it to preserve
internal heap. `setterm ble on|off|default` stores or clears the preference for
the next boot. `ble enable`, `ble disable`, and `ble default` are equivalent
compatibility commands. Disabling BLE does not forget the remembered keyboard
or erase its BLE bond. On a BLE-disabled boot, SolarOS returns the unused
Bluetooth controller and host memory to the internal heap before normal service
initialization.

Discovery through `ble scan`, the BLE Inspector, or the scripting APIs temporarily
pauses automatic keyboard reconnect attempts. Reconnect resumes after the scan.
An existing keyboard connection remains open.

When a keyboard exposes the standard Battery Service, SolarOS subscribes to its
Battery Level notifications and reads the initial level when supported. `ble
status`, the general `status` command, and the Python/Lua BLE status strings
include the latest percentage while that keyboard remains connected.

### BLE inspector TUI

Run `ble` without arguments to open the BLE Inspector TUI. Its Devices,
Services, Chars, and Settings tabs support scanning, connecting, service and
characteristic inspection, characteristic reads and hexadecimal writes, and
BLE keyboard settings. Press Tab to move between tabs. The inspector owns its
GATT connection and disconnects it when the TUI closes. Existing `ble status`,
`ble scan`, and `ble gatt ...` commands remain available for scripts and plain
text use. On a BLE-disabled boot, the Settings tab remains available so BLE can
be enabled for the next boot.

### BLE keepalive and GATT

`ble keepalive on` sends the standard HID Exit Suspend command every 30 seconds
when the connected keyboard exposes a writable HID Control Point. It falls back
to reading the HID Information characteristic when Exit Suspend is unavailable.
The setting persists and is off by default. `ble keepalive` reports the selected
method, the last local operation result, and the attempt count. These operations
do not count as SolarOS user activity. They can prevent sleep when a keyboard
bases its inactivity timer on host HID or GATT traffic, but the keyboard remains
in control of its own power policy, so the result is device-specific. `ble
keepalive off` stops the operations.

BLE GATT usage:

```text
ble gatt status
ble gatt connect <aa:bb:cc:dd:ee:ff> <public|random|rpa_public|rpa_random>
ble gatt pair <six-digit-pin>
ble gatt disconnect
ble gatt services
ble gatt chars <service-index>
ble gatt read <handle>
ble gatt write <handle> <hex...>
ble gatt write-nr <handle> <hex...>
```

The shell GATT session owns one peer and shares the configured connection budget
with app BLE sessions, which may own multiple peers. It cannot read or disconnect
an app-owned connection. Disconnect and
operation timeout retire the connection asynchronously; reconnect can report
busy until cleanup finishes. A write without response waits for local stack
completion, not a remote acknowledgement. Generic scans are unavailable while
any generic peer is active or retiring.

MQTT usage:

```text
mqtt status
mqtt connect [url [username [password]]]
mqtt disconnect
mqtt publish <topic> <payload> [qos] [retain]
mqtt subscribe <topic> [qos]
```

`mqtt connect mqtt://host[:port] [username [password]]` and
`mqtt connect mqtts://host[:port] [username [password]]` save broker settings
in NVS. Later `mqtt connect` reuses the saved settings.

During an interactive display-shell `ping`, `netscan`, or `wait`, the device
continues to process local input and update the screen keyboard. The app-exit
key cancels the command. Escape and Ctrl+C also cancel `ping` and `wait`.

`netscan` accepts a host, same-subnet range, or compact range form. Examples:

```text
netscan 192.168.1.10 22,80,443
netscan 192.168.1.1-50 22
netscan wintermute 22
```

## OTA And Keys

| Command | Usage | Description |
| --- | --- | --- |
| `ota` | `ota status` | Show running and configured OTA state. |
| `ota` | `ota check` | Check signed board/flavor release metadata. |
| `ota` | `ota upgrade` | Download firmware into the inactive OTA partition and reboot into it. |
| `ota` | `ota url [url]` | Show or set the OTA base URL. |
| `ota` | `ota flavor [flavor]` | Show or set target OTA flavor. |
| `ota` | `ota boot 0\|1` | Select an OTA slot and reboot. |
| `sshkey` | `sshkey [status]` | Show default SSH key status. |
| `sshkey` | `sshkey gen [-f] [2048\|3072\|4096]` | Generate `/.ssh/id_rsa` and `/.ssh/id_rsa.pub` (default: RSA-3072). |
| `sshkey` | `sshkey pub` | Print the default public key. |
| `sshkey` | `sshkey rm` | Remove the default key pair. |
| `git` | `git help` | Version projects locally, over SSH or anonymous HTTPS. Install with `pkg install git`. See [Git](git.md). |

OTA resolves the artifact for the compiled board and target flavor from the
configured release index, verifies the signed index, verifies firmware SHA-256,
and writes the inactive ESP-IDF OTA partition. A signed `ota check` also caches
the flavors present for the compiled board in RAM. `ota flavor` completion uses
that verified list. Before a check, completion asks you to run `ota check`;
changing the OTA URL or rebooting clears the list. If the selected flavor is
not present in the checked release, `ota check` lists the flavors that are
available for the compiled board.

## Hardware And Time

See [Hardware and time commands](commands.hardware.md) for display, sensor,
expansion, radio, and clock commands.

## Quick Examples

```text
help
version
pkg
hello SolarOS
board
wifi on
ping wintermute
sshkey gen 3072
ota check
ota upgrade
watch -n 1 battery
daq start /logs/env.csv temperature humidity battery --rate 60
session create shell cdc0 --term auto
session create shell lcd0
xfer send uart0 /logs/payload.bin --zmodem
```

## Quick reference

Run `commands` to list commands compiled into the current firmware, `man TOPIC`
for a focused guide, and `help` for the complete manual tree. Commands are
package-aware, support shell completion where applicable, and use the current
shell working directory for relative paths.
