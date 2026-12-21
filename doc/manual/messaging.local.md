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

The `local` provider connects two Chat identities on one device. Each identity
has its own endpoint, conversation history and outbox routing. Both use the
same Contacts database and Inbox. No radio, server or network is needed
after installation.

Use test data. Anyone using the device can open either side. The example
provides direct messages only and makes no encryption or authentication
claims.

## Quick reference

Use a [signed catalog](native-modules.md#use-a-development-repository)
that includes both example packages. Installing the job also installs
the `messaging-local` library.

```text
pkg install local-sync
messages add local alice
messages add local bob
messages connect alice
messages connect bob
job start local-sync
messages instances
```

Wait for both instances to show `connected`. Open `chat alice`, select
`bob` and press Enter. To reply, press Esc and run `chat bob`. Select
`alice` and press Enter.

```text
contacts list
messages query alice bob
messages conversations
messages list CONVERSATION_ID
messages send CONVERSATION_ID Hello --allow-untrusted
messages outbox
job status local-sync
messages disconnect bob
messages connect bob
job stop local-sync
```

Use the current conversation ID from `messages query` or `messages conversations`.
IDs can change after reboot. Contact IDs, endpoint IDs and conversation IDs
serve different purposes.

## Instances and connections

Choose two distinct instance names of up to 32 UTF-8 bytes each. The name
also supplies the initial contact label. The example accepts no additional
arguments after the name. A third local instance is refused.

`messages add` saves a disabled instance. In the Messages settings form,
`Enabled` accepts `0` or `1`. The **Connections** tab also provides **c** to
enable an instance, **x** to disable it and **s** to start its worker.
One `local-sync` job serves both instances.

| Detail in `messages instances` | Action |
| --- | --- |
| `Disabled` | Run `messages connect NAME`. |
| `Start local-sync` | Run `job start local-sync`. |
| `Waiting for peer` | Add or enable the other instance. |
| `Contact discovery failed` | Check Contacts and storage, then reconnect. |
| The other instance's name | Open the direct conversation. |

Profiles retain the enabled setting across restarts. Run `job start local-sync`
after reboot unless you configured job autostart. Discovery alone leaves the
worker stopped.

## Contacts and trust

In `contacts list`, the row with provider `alice` and name `bob` is Alice's
route to Bob. The other row is Bob's route to Alice. Contacts starts each
endpoint as `discovered`. Keep the two contacts separate for this example.

Chat asks for a second Enter to authorize one send to a discovered endpoint.
The shell equivalent is `--allow-untrusted`. Neither changes trust. Inspect
the endpoint before trusting or blocking it.

```text
contacts show CONTACT_ID
contacts trust CONTACT_ID ENDPOINT_ID
contacts block CONTACT_ID ENDPOINT_ID
```

A block on the sender's endpoint prevents sending. A block on the receiver's
endpoint prevents acceptance and the sender sees a failed delivery.

## Delivery and history

When the worker is stopped or either instance is disabled, sends to an
existing peer stay queued. Restart the job or reconnect the peer to resume.
`delivered` means the receiver's history accepted the message. Opening that
thread in Chat clears its unread count.

SolarOS keeps the live outbox in memory. Restarting the device interrupts
pending sends. Check the history for failures before resending. Removing a
peer makes pending sends to its old address fail. A new instance with the
same name gets a new identity.

`messages remove NAME` deletes that instance and its history. Use
`messages disconnect NAME` to pause delivery while keeping both.

See [Write a messaging provider](messaging.local.tutorial.md) for a complete
exchange and the native ABI calls behind it.
