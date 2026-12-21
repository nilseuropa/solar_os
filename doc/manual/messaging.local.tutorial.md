+++
id = "messaging.local.tutorial"
title = "Write a messaging provider"
section = "build"
summary = "Follow a direct message from Alice to Bob through the native provider ABI"
keywords = "tutorial local provider messaging library job ABI Chat contacts outbox"
packages_any = ["service_native_modules"]
+++
# Write a messaging provider

Start with two people on one device. Alice sends a message and Bob replies.
You can inspect both histories, pause delivery and check the outbox without
setting up a network transport.

Build [messaging-local](../../modules/examples/messaging-local/README.md)
and [local-sync](../../modules/examples/local-sync/README.md) for ESP32-S3.
Select a [signed catalog](native-modules.md#use-a-development-repository)
containing both packages. On [QEMU](qemu.md), use UART0 for shell commands
and the display for Chat.

## Quick reference

For a guided run, install the job and continue at step 1. The commands
below also let you try the whole exchange on a fresh setup.

```text
pkg install local-sync
messages classes
messages add local alice
messages add local bob
messages connect alice
messages connect bob
job start local-sync
messages instances
```

Wait until both instances show `connected`, then find Alice's conversation
with Bob.

```text
contacts list
messages query alice bob
```

Use the returned conversation number in place of `ID`.

```text
messages send ID Hello --allow-untrusted
messages conversations
messages query bob alice
```

On the display, run `chat bob` and open `alice` to reply. See
[Local messaging](messaging.local.md) for all settings.

## Provider lifecycle

Follow the left branch for each new instance. After a reboot, the right
branch restores each saved profile, including its enabled setting.

```text
           discover
              |
       register local
              |
       +------+------+
       |             |
     create       restore
       |             |
     attach        attach
       |             |
    connect    use saved flag
       |             |
       +------+------+
              |
       start local-sync
              |
       deliver messages
              |
       stop local-sync
              |
        unload library
              |
     detach and close class
```

The diagram follows the order used in this tutorial. You can also start
the job first. It calls `discover` and waits for both instances to be
enabled. Stopping the job leaves the library available until unload.

## 1. Find the provider

Run `messages classes`. Look for `local (configurable)`. If it is
missing, use `pkg installed` to check for both `messaging-local` and
`local-sync`. The signed catalog must include the installed library.

Start at `main` in
[messaging_local.c](../../modules/examples/messaging-local/main/messaging_local.c).
It requests four public service tables and registers a library descriptor.
The [library manifest](../../modules/examples/messaging-local/module.toml)
lists the same services and their table sizes in bytes on ESP32-S3.

Follow the descriptor's `api` pointer to
[messaging_local_api.h](../../modules/examples/messaging-local/main/messaging_local_api.h).
Its first field is the standard discovery table. SolarOS finds installed
provider libraries by the `messaging-` prefix and calls `discover` with a
temporary lease. A lease keeps the code available while a caller uses it.

In `discover`, the `operations` table maps Messages actions to callbacks.
`register_library_class` keeps those callbacks loaded until the class
closes. `restore` attaches saved profiles and skips instances already
attached. Try `messages classes` twice. Expect one `local` entry and a
stopped worker.

## 2. Create and enable two instances

```text
messages add local alice
messages add local bob
messages connect alice
messages connect bob
job start local-sync
```

Read `messages add local alice` as a class name followed by an instance
name. The `create` callback calls `create_local_instance`. SolarOS saves the
name, assigns a persistent ID and stores the provider's two-byte profile
with its version and enabled flag.

`attach_instance` gives SolarOS a pointer to Alice's slot in the library.
When you run `messages connect alice`, SolarOS passes that same pointer to
`set_enabled`. The settings form uses the same creation and enable functions.

The [job manifest](../../modules/examples/local-sync/module.toml) declares
the library as a dependency. In
[local_sync.c](../../modules/examples/local-sync/main/local_sync.c),
`start` acquires a lease for the full API and calls discovery in case the
job starts first after reboot. The worker calls `set_running` once at startup
and `poll` repeatedly. This keeps storage writes off the display's tick
callback.

## 3. Check both endpoints

```text
messages instances
contacts list
```

Give the worker a few seconds. Look for `alice` connected to `bob` and `bob`
connected to `alice`. Both contacts should be `discovered`.

| Local instance | Contact shown | Endpoint address |
| --- | --- | --- |
| `alice` | `bob` | Bob's instance ID |
| `bob` | `alice` | Alice's instance ID |

In [transport.c](../../modules/examples/messaging-local/main/transport.c),
`local_discover_peer` looks up the address before adding it. The address fits
in one byte under the current ABI. A contact rename leaves this address
unchanged. The provider never changes an endpoint's trust.

## 4. Send from Alice

```text
messages query alice bob
```

Suppose the shell prints `messages: conversation 2`. Substitute your number
for `2` throughout this example. Try the first send without approving the
discovered endpoint.

```text
messages send 2 Cześć Bob
messages send 2 Cześć Bob --allow-untrusted
```

The first command reports an untrusted endpoint. The second queues one
message. Use `Hello Bob` for an ASCII test. To see the accented letters
in Chat, load the `latin-ext` font pack on the device.

Follow `local_deliver` in `transport.c`.
The two histories show the same message from opposite sides.

```text
Alice sends to Bob
  |
  v
Alice's outbox (queued)
  | outbox_peek
  v
Check peer and trust
  | open Bob's thread
  v
Alice's message (sending)
  | publish_inbound
  v
Bob's history (received)
  | outbox_update
  v
Alice's history (delivered)
```

1. `outbox_peek` reads Alice's oldest pending request. `matches_recipient`
   checks that the original endpoint still addresses Bob. The worker checks
   trust again because Alice could have blocked Bob while he was offline.
2. `local_open_direct(recipient, sender, &incoming)` reverses the roles.
   Bob receives the message in **his** conversation with Alice. Opening the
   contact through SolarOS gives the worker the same thread that Chat uses.
3. `publish_inbound` supplies Bob's conversation key, Alice's name and the
   UTF-8 body. The worker marks the send `delivered` as soon as SolarOS
   accepts it. Bob can read it later.

Two identifiers matter here. `out->id` selects the outbox request for
`outbox_update`. `out->message_key` identifies the message across retries.
Passing it as `provider_message_key` lets SolarOS recognize a repeat delivery.

## 5. Reply from Bob

```text
messages conversations
messages list 2
messages query bob alice
```

Alice's history should show `out delivered`. Look up Bob's conversation
number and run `messages list` with that number. Expect one `in received`
record from Alice.

Run `chat bob` on the display. Select `alice`, press Enter, type `Hello Alice`
and press Enter. Press Enter again when Chat asks for permission. Press Esc
and open `chat alice`. Select `bob` to see the reply in the original thread.
The two histories now show the same exchange from opposite sides.

## 6. Pause and resume delivery

```text
messages disconnect bob
messages send 2 Queued --allow-untrusted
messages outbox
messages connect bob
```

The outbox should show the pending message while Bob is disabled. After
reconnecting, wait a few seconds and check `messages outbox` again. It should
be empty and Bob should have one new message. Pending sends are held in
memory and do not survive a reboot.

## 7. Reload the library

Close Chat and wait for an empty outbox. Run the following commands.

```text
job stop local-sync
pkg unload messaging-local
job start local-sync
messages instances
contacts list
```

The job joins the worker before releasing its lease. The library detaches
the two instances and closes the class on shutdown. Both profiles should
come back enabled, with the original contacts and history. Look up the
conversation numbers again before sending.

## Adapt the transport

Start with the two manifests and `messaging_local_api.h`. Choose
a class name, a unique `messaging-` library ID and a job ID. Match the IDs
in both manifests and update the job's dependency. Keep the discovery table
first. The two functions after it belong to this example's job.

Replace the local address with a stable peer address for your transport.
Keep the lookup scoped to the sending instance. Replace the in-process
handoff with your send and receive operations. Use a stable incoming message
identifier and report `delivered` only when the transport confirms delivery.
If the transport can only confirm sending, use `sent`.

The local example holds a mutex for one delivery pass. For a network
transport, copy the state you need and release the mutex before waiting
for a remote peer. Use `retain_instance` and `release_instance` when work
must keep an instance alive outside a callback.

Repeat the reply, trust, reconnect and reload checks with two real peers.
Keep shared histories, contact policy and user interaction in SolarOS.
