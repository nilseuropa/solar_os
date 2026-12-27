# Plumb application routing

Plumb is an optional SolarOS background job inspired by the Plan 9 plumber and
Volvelle's file-oriented message grammar. A user or program supplies a file,
URI, or explicitly addressed request. The job resolves a destination and uses
the existing session and storage services to arrange delivery.

## Operation

The `plumb` firmware package group is available in the flavor configurator and
included in the `full` and `writerdeck` flavors. The job starts stopped. A user
can start it from the shell or add that command to their startup script.

```text
job start plumb
job status plumb
job stop plumb
```

A running job accepts requests on demand. It owns a validated route table
allocated at startup and releases it on stop. Requests are serialized on the
session scheduler, with a bounded heap workspace allocated for each request.
The job has no dedicated worker stack, timer, drop-directory scan or periodic
filesystem work. Stopped jobs allocate no routing table or request workspace.

## Configuration

`job start plumb --config /sdcard/plumb.conf` loads a UTF-8 text configuration
from mounted storage. Relative config paths use the invoking shell's current
directory. To apply changes, restart the job with the edited file. The built-in
configuration used by `job start plumb` is:

```text
key ctrl+p
scheme http: web
scheme https: web
ext .md edit
ext .txt edit
ext .log less
ext .epub reader
```

Blank lines and lines beginning with `#` are ignored. Each `scheme` or `ext`
line has exactly three whitespace-separated fields. The first matching route
wins, with case-insensitive scheme and extension comparisons. An explicit
`to:` target takes precedence, then the URI scheme, then the file extension.
The target must be an available application accepting the supplied arguments,
or an installed ROM slug. The `key ctrl+LETTER` directive selects the shortcut
in participating apps. Choose a key compatible with their existing controls.

A target may explicitly opt into the open-file convention:

```text
target edit /sdcard/.edit
```

With this declaration the receiver obtains an `open` file in the specified
absolute directory. A `target APP -` declaration selects ordinary argument
launching, which is the default for any target. The optional target directory
must be writable and owned by the recipient. The configured file is capped at
4096 bytes, with up to 32 routes and 32 targets.

## Sending requests

Ctrl+P (or the configured key) operates while the job is running:

| Application | Context |
| --- | --- |
| Shell | Path or URL on the input line |
| Files | Selected file |
| Less | Viewed file and byte position |
| Web | Selected link or current page URL |
| Edit | Selected path or URL text |

Web retains Ctrl+U for clearing its address field. Plumb's shortcut operates
on the page, outside address, search, and form editing. When the selected link
routes back to Web, Web follows it in the current session.

The shell command accepts paths or URIs directly, or typed headers.

```text
plumb notes.txt
plumb https://example.org/
plumb to:edit path:notes.txt line:12 col:3
plumb to:edit path:notes.txt position:+12:3
plumb to:notes focus:no path:notes.txt -- optional body
```

Native modules can discover the `plumb` service (ABI 1) and call `dispatch`
with the typed request. The service is available while the job runs. A cached
service table returns an invalid-state error if the job is stopped. Dispatch
returns a verdict and resolved target. A launch verdict means the session
scheduler accepted the open request; a receiver may still report its own load
or startup error.

## Message and delivery contract

The wire grammar remains UTF-8 key/value headers followed by an optional
blank line and body. For example:

```text
to:edit
wdir:/sdcard/notes
path:todo.md
line:12
col:3
focus:yes
```

Keys are lowercase ASCII with optional digits and hyphens. Header values can
contain spaces, but control characters, duplicate keys, invalid UTF-8 and
out-of-range fields are rejected. The limits are 2048 bytes for the entire
message, 32 headers, and 255 bytes per key, value or resolved path. The sender
may use a `position` request argument (`+CURSOR` or `+LINE:COL`); the dispatcher
encodes it as `cursor` or `line`/`col` headers. Offsets are bytes and line/column
positions are one-based. Relative paths resolve against `wdir`.

The common parser retains the Volvelle transport and payload fields (`to`,
`src`, `id`, `wdir`, `focus`, `path`, `cursor`, `line`, `col`, `page`, `mode`,
`url`) and preserves unknown payload keys in open-file serialization. The
current typed native request supports `to`, `url`, `path`, `wdir`, `position`,
`body`, `body_length` and `focus`.

For argv delivery the path or URI is passed as one argument via the existing
session API, in the caller’s display or port session when supported by the
recipient. Background native callers use the focused display. Position metadata uses the target's argument convention. These
interactive launches require `focus:yes`. An already-owned application returns
`dropped-busy`, preserving its existing session and unsaved content.

For configured open-directory targets the dispatcher publishes a bounded
`open` request with transport headers removed. `focus:no` stages the request
without launching or foregrounding an app; a compatible receiver can consume
it on its next activation. A `focus:yes` request launches an idle recipient
with no file argument. An active recipient returns busy for focused requests.
Edit consumes configured open requests on bare launch or resume and preserves
unsaved changes. Bodies are supported for open-directory recipients. An
argv-only recipient rejects a body it cannot consume.

Installed ROM slugs are resolved on demand from the existing
`sys/app/<slug>/<slug>.rom` layout when no registered application owns the
name. The future Uxn-side `sys/plumb` integration can use the native dispatch
interface and this grammar. There is no filesystem drop consumer in the job.
