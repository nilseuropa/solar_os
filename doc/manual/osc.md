+++
id = "osc"
title = "Open Sound Control"
section = "network"
summary = "Discover resources and bindings, control parameters, subscribe to live values and monitor OSC over UDP or TCP"
aliases = ["open-sound-control"]
keywords = "osc open sound control udp tcp discovery synth funcgen parameter stream event control binding telemetry"
packages_any = ["service_osc", "job_osc"]
+++
# Open Sound Control

SolarOS implements a bounded OSC 1.0 subset over IPv4 UDP or TCP. It accepts exact
addresses for live native application parameters and explicitly bound scalar
stream sinks and complete typed record sinks. It sends named stream, record, event-stream, parameter or normalized-control
bindings to one configured target and serves independent runtime subscriptions
to requesting clients.

UDP is the default transport. Use TCP for an ordered, connection-oriented
transport with the same message and bundle format.

```text
job start osc transport=tcp listen=9000
job start osc transport=tcp listen=9000 target=192.168.1.50:9001
```

TCP uses a four-byte big-endian packet length as defined by OSC 1.0.
The worker supports up to four incoming TCP connections and one configured
outbound connection. Connection buffers are allocated when TCP mode starts
and prefer PSRAM. The worker reconnects to its configured target and sends
the current scalar values after reconnection. Each connection buffers one
incoming packet and one outgoing packet. An incomplete frame or blocked send
closes the connection after two seconds.

OSC has no authentication or encryption. Keep the job stopped until it is
needed. Use it only on a trusted LAN or SoftAP, or carry the traffic through a
trusted WireGuard tunnel. The optional `peer=` setting restricts incoming
packets to one IPv4 address; it is an allowlist, not authentication.

## Incoming parameters

Start the job with a UDP listening port:

```text
job start osc listen=9000
```

The default port is `9000`. Incoming addresses map automatically to parameters
registered by the currently running application. Use the parameter address for
native units, or append `/normalized` for a normalized value:

```text
/solaros/parameter/synth/filter/cutoff
/solaros/parameter/synth/filter/cutoff/normalized
/solaros/parameter/synth/osc2/mix
/solaros/parameter/funcgen/frequency
```

The native address accepts exactly one OSC float32, int32, `True`, or `False`
argument in the parameter's native unit. The `/normalized` address accepts one
float32 in the range `0.0..1.0`, or `True` and `False` for the endpoints. It
rejects int32 arguments so integer native values cannot be mistaken for
normalized values.

SolarOS converts the address after `/solaros/parameter/` from slash components
to the native dotted path. The parameter service applies the declared range,
linear or logarithmic curve, and step quantization. Synth and Funcgen publish
their parameters only while they are running, so a write to a closed
application increments the `unknown` counter.

OSC bundles are accepted with at most two bundle levels and eight messages
or mapped updates per packet. UTC timetags carry acquisition time for telemetry;
commands are applied at local receipt without scheduled execution. Address patterns,
blobs, MIDI values, automatic echo and OSCQuery are unsupported.
Packets are limited to 512 bytes and accepted traffic is limited to 100 packets
per second.

## Composed records

Record streams publish a schema of ordered named fields, each with a type and
unit. A read produces one source timestamp and a validity mask, with bit zero
corresponding to the first field. The robot and IMU providers expose records
such as `diff_drive.base.odom`, `diff_drive.base.twist`, `robot.joints` and
`imu.imu0`. The paired drive command sink is `diff_drive.base.cmd_vel`.

```text
stream schema diff_drive.base.odom
osc query xiao:9000 records imu.imu0
osc bind odometry publisher diff_drive.base.odom /base/odom rate=20
osc subscribe xiao:9000 record diff_drive.base.odom /base/odom rate=20
osc bind drive subscriber diff_drive.base.cmd_vel /base/cmd_vel
```

A record binding or subscription sends all schema fields in order by default,
preceded by the source uptime in microseconds (`h`, signed int64) and a validity
mask (`i`). Invalid fields carry zero with their validity bit clear. When the
system UTC clock is available, a bundle NTP timetag marks the source sample time;
otherwise the bundle timetag is immediate. `timestamp=none|arg|bundle|both`
selects timestamp representation and `validity=off` omits the validity argument
(only complete valid samples are emitted). `mask=N` selects the field bits in
schema order; zero selects all. Validity bits in a projected layout correspond
to the selected field order. `send=change` compares selected values and validity,
excluding timestamps; the normal `rate=` and `delta=` options apply.

Users can register their own scalar composition on the device:

```text
stream compose navigation x=diff_drive.base.odom.x y=diff_drive.base.odom.y yaw=diff_drive.base.odom.yaw
stream schema navigation
osc bind nav publisher navigation /nav timestamp=none validity=off rate=10
stream uncompose navigation
```

Delete a binding with `osc unbind nav` when it is no longer needed. A user
composition samples each source in sequence and timestamps the composition
itself. Native default odometry and IMU records read one provider snapshot.
The paired command sink accepts both values in one message and commits them
under one local command timestamp. The legacy scalar leaves under `cmd_vel`
remain independently writable.

## Incoming stream bindings

Map an exact OSC address and a zero-based argument index to a writable float32
scalar stream:

```text
osc bind base-linear subscriber diff_drive.base.cmd_vel.linear /base/cmd_vel arg=0
osc bind base-angular subscriber diff_drive.base.cmd_vel.angular /base/cmd_vel arg=1
job start osc listen=9000 peer=192.168.1.50
```

The example maps a message with type tags `,ff` and arguments `0.02, 0.0` to
the drive's linear and angular command streams. Start the robot to make its
streams available. The same binding syntax works for
`robot.joint.<name>.command`, standalone controller setpoints, servo commands
and other scalar sinks. `arg=` defaults to zero and
accepts 0..7. Messages accept up to eight float32, int32 or Boolean arguments.
Values retain the target stream's native unit, without normalization or scaling.

A desktop Python sender can send both values in one UDP packet:

```python
import socket
import struct
import time

def osc_string(text):
    data = text.encode("ascii") + b"\0"
    return data + b"\0" * (-len(data) % 4)

packet = (osc_string("/base/cmd_vel") + osc_string(",ff")
          + struct.pack(">ff", 0.02, 0.0))
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sender:
    for _ in range(40):
        sender.sendto(packet, ("192.168.1.40", 9000))
        time.sleep(0.05)
```

This publishes at about 20 Hz for two seconds. Each received packet updates
the mapped streams once. The receiver never repeats a cached command between
packets, so stopping the sender allows the target's command watchdog to expire.
Commands use local receipt/write time; remote-clock synchronization and
out-of-order packet detection are not provided.

All mapped arguments and target types, directions and declared ranges are
checked before any stream in that message is written. Writers are acquired
together on the first valid message and held until `job stop osc`, unbind or
clear. Configuration alone does not claim outputs. A missing stream is retried
on the next packet. A target already owned by another writer is rejected.
Only one receive binding may target a given stream.

Writes within a message or bundle are sequential, not an atomic transaction.
A provider failure can leave a partial update. Malformed packets are rejected
before any update; immediate bundles share the eight-update limit. Extra
numeric arguments are allowed, but every mapped argument must be present.
The `/solaros/parameter/` namespace remains reserved for parameter writes.

Stopping OSC releases writers without sending an extra value; the target's
hold/stop/watchdog policy applies. Stop OSC before stopping a robot whose
streams it holds. Failed closes retain the binding and handle for retry with
`osc unbind` or `osc clear`.

## Registry discovery

The running OSC job answers standalone queries on its listening port.
UDP replies go to the requester's IP address and source port. TCP replies
use the requesting connection. The `peer=` filter and inbound packet
rate limit apply to queries too. Discovery reads live registry and binding metadata
without opening streams, claiming writers or invoking parameter providers.

The shell can browse another SolarOS node.

```text
osc query xiao:9000 node
osc query xiao:9000 streams
osc query xiao:9000 parameters
osc query xiao:9000 bindings
osc query xiao:9000 subscriptions
osc query xiao:9000 streams imu.imu0
osc query xiao:9000 records imu.imu0
osc query xiao:9000 parameters diff_drive.base.wheel_radius
osc query tcp://xiao:9000 streams
```

Listing queries enumerate the live registry. Adding a name shows the full
descriptor for that resource. Use `records STREAM` to discover a composed
record's field layout. The shell correlates replies to each request
and retries UDP queries on timeout. Ctrl+C cancels the command.

| Request address | Type tags | Arguments | Reply address |
|---|---|---|---|
| `/solaros/query/node` | `,i` | request ID | `/solaros/reply/node` |
| `/solaros/query/streams` | `,ii` | request ID, zero-based index | `/solaros/reply/streams` |
| `/solaros/query/streams` | `,is` | request ID, stream ID | `/solaros/reply/streams` |
| `/solaros/query/parameters` | `,ii` | request ID, zero-based index | `/solaros/reply/parameters` |
| `/solaros/query/parameters` | `,is` | request ID, dotted parameter path | `/solaros/reply/parameters` |
| `/solaros/query/bindings` | `,ii` or `,is` | request ID, index or binding name | `/solaros/reply/bindings` |
| `/solaros/query/subscriptions` | `,ii` or `,is` | request ID, index or decimal subscription ID string | `/solaros/reply/subscriptions` |

The node reply has tags `,iisii` and contains the echoed request ID,
registry query version (currently 3), hostname, stream count and parameter
count. All resource listing replies begin with three int32 values.
These are the echoed request ID, the queried index (−1 for a named lookup)
and the current registry count. A missing entry returns just these three
values. Enumerate indices from zero, or query an exact ID or path. Each
query receives one reply of at most 512 bytes, so it can be retried
independently. Registry counts and indices reflect the live registry and
may change between queries.

Stream descriptors append the following arguments in order.

| Type tags | Fields |
|---|---|
| `ssssssssss` | ID, provider, device, type, direction, sharing, format, unit, summary, current owner |
| `iiff` | Active handles, scalar-range available (0 or 1), minimum, maximum |
| `siiii` | Audio sample format, sample rate, channels, bits per sample, frames per block |
| `siii` | Video codec, width, height, JPEG quality |

Media-specific fields use empty strings or zero for other stream types.
The minimum and maximum are zero when the scalar-range flag is zero.

Parameter descriptors append six strings followed by three float32 arguments
(`ssssssfff`). These are the path, owner, name, label, unit, curve, minimum,
maximum and step. Use the returned dotted path to construct the parameter write
address described above.

Binding descriptors append `sssssssifiii`. The seven strings are the name,
source type, source ID/path, OSC address, direction, value type and edge.
They are followed by the interval in milliseconds, delta, send-always flag,
argument index and binding ID. Source types include `stream`, `control`,
`parameter` and `parameter-normalized`. Receive bindings use the argument index.

Subscription descriptors append `sssssssifiiii`. The strings are the decimal
subscription ID, source type, source ID/path, OSC address, peer endpoint, value
type and edge. They are followed by interval in milliseconds, delta,
send-always flag, remaining lease in milliseconds, sent count and last error.
Subscriptions and bindings have independent registries.

## Parameter get and set

Query the current value or set a parameter and read back its effective value.

```text
osc get xiao:9000 synth.filter.cutoff
osc set xiao:9000 synth.filter.cutoff 1200
osc get tcp://xiao:9000 synth.filter.cutoff --normalized
osc set xiao:9000 synth.filter.cutoff 0.5 --normalized
```

Reads invoke the live parameter getter. Writes use the existing parameter
service, including its range, step, normalization curve and writer claim
checks. A successful set returns the current value from the getter after
the write. A subsequent local change can affect that readback. The shell
retries UDP reads on timeout. A set is sent once because a lost reply does
not establish whether the provider already applied the write.

| Request address | Type tags | Arguments |
|---|---|---|
| `/solaros/request/parameter/get` | `,isi` | request ID, dotted path, normalized flag (0 or 1) |
| `/solaros/request/parameter/set` | `,isif` | request ID, dotted path, normalized flag, value |

The reply address is `/solaros/reply/parameter`, with tags `,iisf` on success
(request ID, status 0, path, current value), or `,iis` on error (request ID,
SolarOS ESP error code, path). A failed readback is reported as an error even
if the write succeeded. Native units are the default, with normalized values
in the range 0..1. The direct parameter write addresses remain available for
continuous control.

## Runtime subscriptions

A client can discover configured outgoing bindings and subscribe to their
existing addresses and sampling settings, or request additional data using
a resource from the registry. Start the OSC job on the source device.
On the receiver, `osc subscribe` starts the local OSC job with its default
settings when stopped. Start it explicitly first to choose its listening
transport, port or peer restriction.

```text
job start osc listen=9000
osc subscribe xiao:9000 binding ambient
osc subscribe xiao:9000 stream battery /device/battery rate=2
osc subscribe xiao:9000 stream gpio17 /button edge=both
osc subscribe tcp://xiao:9000 parameter synth.filter.cutoff /synth/cutoff
osc subscribe xiao:9000 parameter-normalized synth.osc2.mix /synth/mix
```

The receiver's OSC job owns the runtime binding and requesting socket.
The shell returns the local subscription ID and initial status. The job
renews the 15-second lease every five seconds, retries pending requests
and recreates subscriptions after disconnect or lease loss. Updates enter
the normal OSC receive path, including any local receive bindings and
diagnostic tap. The receiver can use either UDP or TCP subscriptions
independent of its listening transport.

```text
osc subscriptions
osc bindings
osc monitor /device/battery
osc hz /device/battery window=5
osc unsubscribe 1
```

The local ID displayed by `osc subscribe` is used with `osc unsubscribe`.
`osc bindings` shows configured bindings and active runtime subscriptions
on both the source and receiver. `osc subscriptions` lists the runtime
subscriptions only, distinguishing subscriptions served by the source from
those requested by the receiver. Inspect source-side subscriptions remotely
with `osc query xiao:9000 subscriptions`.
Stopping a diagnostic command leaves subscriptions running. Unsubscribe
requests are retried; stopping the job cancels its subscriptions and closes
their sockets. If removal cannot reach the source, the lease expires.
The receiver supports up to 16 subscriptions to four distinct remote
endpoints, sharing one connection per endpoint. The OSC server supports
up to 16 simultaneous served subscriptions independent of its 16 configured
bindings. The `peer=` filter and inbound rate limit apply to management
requests and received subscription data.

Direct subscriptions accept readable scalar, event and record streams and
live parameters. For scalar sources, the worker uses non-consuming observation
when the provider supports it, otherwise opens, reads and closes a normal
source handle. Existing stream sharing and ownership rules apply. Audio,
video, byte streams and write-only sinks cannot be subscribed over this OSC
interface. A temporarily unavailable source is retried at its configured
interval.

Scalar and parameter subscriptions send their initial value and then send
on change by default. Use `send=always` for periodic data even when the value
is constant. `rate=0.1..100` Hz and `delta=` follow outgoing binding semantics.
Event subscriptions default to both sampled edges and accept
`edge=rising|falling|both`; their first sample establishes the baseline.
Record subscriptions default to periodic updates and accept the same
`mask=`, `timestamp=`, and `validity=` options as record publishers.
Named binding subscriptions inherit the existing send settings and end if
that binding is removed. Receive bindings cannot be subscribed. Direct
subscriptions accept full registry parameter paths. The current native
binding configuration has a 47-character source ID/path limit.

The wire protocol supports standalone management messages on either transport.

| Request address | Type tags | Arguments |
|---|---|---|
| `/solaros/request/subscribe` | `,isssifiii` | request ID, kind, source, address, interval ms, delta, send-always flag, edge, lease ms |
| `/solaros/request/renew` | `,iii` | request ID, subscription ID, lease ms |
| `/solaros/request/unsubscribe` | `,ii` | request ID, subscription ID |

Kind is `binding`, `stream`, `record`, `parameter` or `parameter-normalized`. For
`binding`, source is the configured binding name; the address and sampling
options are ignored. Direct subscriptions use an exact OSC address, interval
10..10000 ms, non-negative delta, send-always flag 0 or 1, and edge -1 for
default, 0 for rising, 1 for falling or 2 for both. The lease is 1000..60000 ms. A record subscription can append an int32
layout argument (`,isssifiiii`) selecting fields in bits 0–15, source
uptime in bit 16, bundle timetag in bit 17 and validity in bit 18. Set bit 30
for an explicitly chosen layout. The default selects all fields and includes
both timestamps and validity.

All three requests reply to `/solaros/reply/subscription` with `,iii` (request
ID, status, subscription ID). Status 0 means success. Other values are
SolarOS ESP error codes. Use a unique request ID for each new subscription;
retry the same request ID and configuration from the same endpoint to obtain
the existing subscription ID. Only the owning UDP IP/port or TCP connection
can renew or remove a subscription. Updates use that same endpoint or
connection and ordinary OSC float32 or integer messages at the chosen address.
The `/solaros/request/`, `/solaros/query/` and `/solaros/reply/` namespaces are
reserved for management.

## Diagnostics

Observe incoming traffic at the local OSC job without changing its dispatch
or bindings. Only messages that pass the peer filter and rate limit are tapped,
including unbound messages, management requests, bundled messages and updates
from job-managed remote subscriptions.

```text
osc monitor
osc monitor /base/odom
osc hz /base/odom window=5
```

The monitor displays the source IP/port, exact address, type tags and decoded
arguments. Diagnostic strings have terminal control bytes replaced. The
rate command counts matching messages, including each message within a bundle,
and reports received frequency, minimum and maximum inter-arrival interval,
and jitter (standard deviation of the intervals in milliseconds) once per
second. The window is 1..10 seconds, default 5, and uses the most recent
completed seconds. For change-only bindings the result measures actual
received messages; use `send=always` on the source to measure periodic traffic.

One diagnostic shell can tap the job at a time. The 16-packet observation
queue is bounded and reports diagnostic drops if the console falls behind.
Both commands run until Ctrl+C, Esc, app exit or port disconnection.

## Sending from the shell

Send one OSC message directly, without bindings or a running OSC job:

```text
osc send 192.168.1.238:9000 /base/cmd_vel 0.02 0
```

The destination is an IPv4 address or hostname followed by a port from 1
to 65535. Prefix it with `tcp://` to send over TCP.

```text
osc send tcp://192.168.1.238:9000 /base/cmd_vel 0.02 0
```

One to eight finite numeric values are encoded as float32 arguments
in a single message, in the order supplied. The example sends type tags `,ff`;
the receive bindings above map its values to linear and angular velocity.

Use the same repeat options as `stream write` when the receiver needs timely
updates:

```text
osc send 192.168.1.238:9000 /base/cmd_vel 0.02 0 --rate 20 --duration 2
```

`--rate` accepts integer rates from 1 to 100 Hz. Without `--duration`, publishing
continues until Ctrl+C, Esc, app exit, or disconnection. `--duration` accepts
0.001..86400 seconds and requires `--rate`. Missed periods are skipped rather
than followed by a catch-up burst. The socket closes on completion, cancellation
or failure. No extra zero command is sent on exit; the receiver's watchdog or
hold policy applies. Sending does not change the OSC job or its bindings.
Tab completes `send` and the unused repeat options after the values.

## Outgoing bindings

Set one destination when the job starts:

```text
job start osc listen=9000 target=192.168.1.50:9001
```

Bindings have stable semantic names and user-selected OSC addresses:

```text
osc bind ambient publisher temperature /room/temperature rate=2 delta=0.1
osc bind voltage publisher battery /device/battery rate=1 delta=0.01
osc bind cutoff-out control cutoff /surface/cutoff
osc bind cutoff-feedback parameter synth.filter.cutoff /synth/cutoff
osc bind mix-feedback parameter-normalized synth.osc2.mix /synth/mix
osc bind button publisher gpio17 /surface/button edge=both
```

Scalar streams and parameters send a float32 in their native unit. The
`parameter-normalized` source sends the normalized parameter value.
Named controls send
a normalized float32 in the range `0.0..1.0`; calibration, smoothing, deadband,
and inversion remain owned by `service.controls`. Event streams send int32 `1`
on a rising edge and int32 `0` on a falling edge, filtered by
`edge=rising|falling|both`.

`rate=` accepts `0.1..100` Hz and defaults to 50 Hz. Scalar and control
bindings are change-only by default. `delta=` sets the minimum change in the
source's native value, while `send=always` sends the current value at each rate
interval. A missing source remains configured and is retried automatically.

Current GPIO event streams expose sampled state. They are not interrupt-edge
queues, so OSC can miss a pulse that starts and ends between samples. OSC does
not read the foreground input queue and cannot steal keyboard events from the
active application.

Inspect or remove runtime bindings with:

```text
osc bindings
osc unbind ambient
osc clear
```

Bindings are volatile. Put the `osc bind` and `job start osc` commands in
`/.shell/startup` when they must be restored after reboot.

## Python and Lua

Both runtimes expose the same native OSC service as `solaros.osc`:

```python
solaros.osc.bind_stream(
    "ambient", "temperature", "/room/temperature", 2.0, 0.1
)
solaros.jobs.start(
    "osc", ["listen=9000", "target=192.168.1.50:9001"]
)
```

Lua uses the same names and positional arguments. `bind_stream`, `bind_event`,
`bind_control`, `bind_parameter` and `bind_receive` return binding IDs.
`bind_parameter(name, path, address[, rate_hz, delta, send_always, normalized])`
publishes a parameter in native units by default or normalized units when
the final Boolean is true. `bindings()` returns the complete
runtime state; `unbind()` and `clear()` remove definitions. The optional rate
is in Hz, scalar-stream delta uses native units, and the final Boolean selects
send-always behavior for scalar and control bindings.

`bind_receive(name, stream, address[, argument])` creates an incoming binding;
the argument index is zero-based in both runtimes. Receive records include
`direction="receive"`, `source` (the local target stream), `argument`,
`target_available`, `target_claimed`, `received`, `write_errors`,
`last_receive_ms` and `last_error`. `clear()` reports cleanup errors rather
than discarding a writer that could not be closed.

`encode_float(address, value)` and `encode_int(address, value)` return binary
messages for managed UDP APIs. `dispatch(packet)` applies the same bounded
parameter/stream parser used by the OSC job and reports message, applied, unknown, and
rejected counts. `limits()` reports the public packet, address, binding,
bundle, update, and rate bounds. Socket ownership and filtering remain with the
native job and `solaros.jobs` API.

## SolarOS controller and synth devices

A normalized address lets one SolarOS device use a calibrated physical control
to drive a parameter on another device without duplicating its native range or
curve. On the controller device:

```text
control create cutoff adc1 100 3200 smooth=20 deadband=8
osc bind cutoff-out control cutoff /solaros/parameter/synth/filter/cutoff/normalized
job start controls
job start osc target=192.168.1.40:9000
```

On the synth device:

```text
job start osc listen=9000 peer=192.168.1.30
synth
```

The controller sends `0.0..1.0`. The synth device converts it through the live
parameter's logarithmic cutoff curve and native range.

## Status and filtering

```text
job start osc listen=9000 target=192.168.1.50:9001 peer=192.168.1.50
job status osc
job stop osc
```

Detailed job status reports the listening port, target, peer filter, inbound
packet/application/error counters, outbound sends and failures, source errors,
binding count and served and requested subscription counts. `osc bindings`
shows outgoing source state and send counters, incoming argument mappings,
target claims, receive/write-error counters, last receive time and last
error, and the status of both served and requested runtime subscriptions.

## Quick reference

```text
job start osc [transport=udp|tcp] [listen=port] [target=host:port] [peer=ipv4]
job status osc
job stop osc
osc bindings
osc send <[tcp://]host:port> <address> <value> [value ...] [--rate 1..100] [--duration seconds]
osc query <[tcp://]host:port> node|streams|parameters|bindings|subscriptions [name]
osc query <[tcp://]host:port> records <stream>
osc get <[tcp://]host:port> <path> [--normalized]
osc set <[tcp://]host:port> <path> <value> [--normalized]
osc subscribe <[tcp://]host:port> binding <name>
osc subscribe <[tcp://]host:port> stream|record|parameter|parameter-normalized <source> <address> [rate=hz] [delta=value] [send=change|always] [edge=rising|falling|both]
    record options: [mask=bits] [timestamp=none|arg|bundle|both] [validity=on|off]
osc subscriptions
osc unsubscribe <subscription-id>
osc monitor [address]
osc hz <address> [window=seconds]
osc bind <name> parameter|parameter-normalized <path> <address> [rate=hz] [delta=value] [send=change|always]
osc bind <name> publisher <stream> <address> [rate=hz] [delta=value] [send=change|always]
osc bind <name> publisher <event-stream> <address> edge=rising|falling|both [rate=hz]
osc bind <name> control <control> <address> [rate=hz] [send=change|always]
osc bind <name> subscriber <scalar-or-record-sink> <address> [arg=0..7 for scalar streams]
osc unbind <name>
osc clear
```

Python/Lua: `solaros.osc.bindings`, `bind_stream`, `bind_event`,
`bind_control`, `bind_parameter`, `bind_receive`, `unbind`, `clear`, `encode_float`, `encode_int`, `dispatch`,
and `limits`.
