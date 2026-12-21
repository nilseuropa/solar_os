+++
id = "messaging.local.tutorial"
title = "Write a messaging provider"
section = "build"
summary = "Follow a direct message from Alice to Bob through the native provider ABI"
keywords = "tutorial local provider messaging library job ABI Chat contacts outbox"
packages_any = ["service_native_modules"]
+++
# Write a messaging provider

Follow a direct message from Alice to Bob on one device. Two projects
under `modules/examples` use the public native ABI.

- `messaging-local` registers the provider and delivers messages.
- `local-sync` runs one worker for both directions.

SolarOS manages contacts, trust, conversation history and the outbox.

Build both examples for ESP32-S3 and select a
[signed catalog](native-modules.md#use-a-development-repository) containing
both packages. Use a serial shell for the commands and the display for Chat.

## 1. Register the provider

```text
pkg install local-sync
messages classes
```

Look for `local (configurable)`. Installing the job also installs its
library. SolarOS finds installed libraries with the `messaging-` prefix
in the saved catalog.

Start at `main` in `messaging-local/main/messaging_local.c`. It requests
the four public services declared in `messaging-local/module.toml` and
registers a library descriptor. Its `api` points to the table defined in
`messaging_local_api.h`. The first field is the standard discovery table.

SolarOS calls `discover` with a temporary lease that keeps the library
loaded. `register_library_class` binds the `local` class to its callbacks.
`restore` attaches saved instances and skips any already attached. Run
`messages classes` again. You should still see one `local` entry.

```text
         discover
             |
      register local
       /           \
    create       restore
       |            |
    attach        attach
       |            |
    connect     saved flag
       \           /
      start local-sync
             |
      deliver messages
             |
      stop local-sync
             |
       unload library
```

## 2. Connect Alice and Bob

```text
messages add local alice
messages add local bob
messages connect alice
messages connect bob
job start local-sync
```

For `messages add local alice`, the `create` callback calls
`create_local_instance`. SolarOS assigns a persistent ID and saves Alice's
name and two-byte profile (version and enabled flag). `attach_instance`
associates Alice's slot in the library with that ID. SolarOS passes the
slot back to `set_enabled` when you connect Alice. The Messages settings
form uses the same functions.

`local-sync/module.toml` declares the library dependency. In
`local-sync/main/local_sync.c`, `start` acquires a lease for the full API
and calls `discover` so the job can start before Messages opens. The worker
calls `set_running(true)`, then polls both directions. This keeps storage
writes off the UI thread.

## 3. Check both endpoints

```text
messages instances
contacts list
```

Wait for both instances to show `connected`. Each should have one
`discovered` endpoint for the other.

| Instance | Contact | Endpoint address |
| --- | --- | --- |
| `alice` | `bob` | Bob's instance ID |
| `bob` | `alice` | Alice's instance ID |

In `messaging-local/main/transport.c`, `local_discover_peer` looks up the
peer's one-byte address before adding a contact. This preserves existing
contact names and trust settings.

## 4. Send from Alice

Run `messages query alice bob`. Substitute the returned conversation
number for `ID` in Alice's commands below.

```text
messages send ID Hello Bob
messages send ID Hello Bob --allow-untrusted
```

The first send fails because Bob's endpoint is untrusted. The second
authorizes one send. Follow `local_deliver` in `transport.c`.

```text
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

1. `matches_recipient` checks that the original endpoint still addresses
   Bob. The worker rechecks trust because Alice may have blocked Bob
   while he was offline.
2. `local_open_direct(recipient, sender, &incoming)` reverses the roles.
   The worker opens Bob's conversation with Alice through Contacts,
   using the same thread as Chat.
3. `publish_inbound` supplies Bob's conversation key, Alice's name and
   the UTF-8 body. Once SolarOS accepts it, the worker marks Alice's
   send as `delivered`.

`out->id` selects the request for `outbox_update`. Passing
`out->message_key` as `provider_message_key` lets SolarOS recognize
a repeated delivery.

## 5. Verify the exchange

Run `messages list ID` and look for `out delivered`. Run
`messages query bob alice` and use Bob's conversation number with
`messages list`. Expect one `in received` record from Alice.

Open `chat bob`, select `alice` and reply. Confirm the send when prompted.
Close Chat and check Alice's history for the reply.

Disconnect Bob and send another message using Alice's conversation ID.

```text
messages disconnect bob
messages send ID Queued --allow-untrusted
messages outbox
messages connect bob
```

The message stays queued until Bob reconnects. Wait for the outbox to
empty and check that Bob received one copy.

## 6. Reload the library

```text
job stop local-sync
pkg unload messaging-local
job start local-sync
messages instances
contacts list
```

The job joins the worker before releasing its lease. On unload the
library detaches both instances and closes the class. Restarting the job
restores the saved profiles. Check that the contacts and histories remain.

## Adapt the transport

Choose a unique class name, `messaging-` library ID and job ID. Update
both manifests and the shared header. Keep the discovery table first.
The two functions after it are specific to this worker.

Replace the local address and delivery code in `transport.c`. For a network
transport, release the mutex before waiting for a peer. Use `retain_instance`
and `release_instance` for work that outlives a callback. Report `sent` until
the transport can confirm delivery.

## Quick reference

| Operation | Entry point |
| --- | --- |
| Register the provider class | `discover` in `messaging_local.c` |
| Create or restore an instance | `create_local_instance` or `restore`, then `attach` |
| Acquire the library and start the worker | `start` in `local_sync.c` |
| Find contacts and deliver messages | `local_discover_peer` and `local_deliver` in `transport.c` |
| Stop the worker and release the lease | `stop` in `local_sync.c` |
| Detach instances and close the class | `shutdown` in `messaging_local.c` |

See [Local messaging](messaging.local.md) for commands and
[Messaging providers](native-library.md#messaging-providers) for the ABI.
