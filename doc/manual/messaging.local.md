+++
id = "messaging.local"
title = "Local messaging"
section = "service"
summary = "Exchange direct messages between two instances on one device"
aliases = ["messaging-local", "local-sync"]
keywords = "local chat contacts inbox messages provider outbox local-sync"
packages_any = ["service_messaging"]
+++
# Local messaging

The `local` provider connects two Chat identities on one device. Each has
its own conversation history. Both share Contacts and Inbox. Anyone using
the device can read both sides, so use test messages.

## Start a conversation

Select a [signed catalog](native-modules.md#use-a-development-repository)
that includes both example packages. Installing `local-sync` also installs
the `messaging-local` library. Once installed, the example works offline.

```text
pkg install local-sync
messages add local alice
messages add local bob
messages connect alice
messages connect bob
job start local-sync
messages instances
```

Wait for both instances to show `connected`. Run `chat alice`, select
`bob` and press Enter. Type a message and press Enter. Chat asks for a
second Enter to authorize a single send to a discovered endpoint.
Press Esc and run `chat bob` to read the message and reply.

In `contacts list`, Alice's endpoint for Bob and Bob's endpoint for Alice
have independent trust settings. Keep the two contacts separate. See
[Messaging](messaging.md) for trust and blocking commands.

## Connections

Choose two distinct names of up to 32 UTF-8 bytes each. The provider uses
each name as the initial contact label. It accepts no extra arguments or
third instance.

`messages add` saves a disabled instance. In the Messages settings form,
set **Enabled** to `1` to connect or `0` to disconnect. Both instances use
one worker. After reboot, the enabled settings persist. Start `local-sync`
again unless the job starts automatically.

| Detail in `messages instances` | Action |
| --- | --- |
| `Disabled` | Run `messages connect NAME`. |
| `Start local-sync` | Run `job start local-sync`. |
| `Waiting for peer` | Add or enable the other instance. |
| `Contact discovery failed` | Check Contacts and storage, then reconnect. |
| The other instance's name | Open the direct conversation. |

## Delivery and history

Stopping the worker or disconnecting a peer pauses delivery. Pending
messages stay in memory until delivery resumes or the device restarts.
`delivered` means the receiver's history accepted the message. Opening
that thread in Chat clears its unread count.

`messages remove NAME` deletes the instance and its history. A new
instance with the same name gets a new identity. Messages queued for the
old address cannot reach the replacement.

See [Write a messaging provider](messaging.local.tutorial.md) to follow
one message through the code.

## Quick reference

```text
messages instances
job status local-sync
messages query alice bob
messages list CONVERSATION_ID
messages send CONVERSATION_ID Hello --allow-untrusted
messages outbox
messages disconnect bob
messages connect bob
job stop local-sync
job start local-sync
```

Use the conversation ID returned by `messages query`. Look it up again
after a restart. `--allow-untrusted` authorizes one send and leaves the
endpoint's trust unchanged.
