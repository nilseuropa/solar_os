# Local messaging provider

`messaging-local` registers the `local` class through the public native ABI.
The [local-sync](../local-sync/) job delivers direct messages between two
Chat identities on one device.

Build with ESP-IDF 6.1 and `cmake --build build --target typed_elf`. The artifact
is `solaros_native_messaging_local.library.elf`. Include both examples in a
[signed catalog](../../../doc/manual/native-modules.md#use-a-development-repository).
SolarOS uses the catalog to discover installed `messaging-` libraries.

```mermaid
flowchart LR
    job["local-sync"] -->|poll| provider["messaging-local"]
    provider <-->|Native ABI| services["Contacts and messaging services"]
    chat["Chat"] <--> services
    services -->|Notify| inbox["Inbox"]
```

See [Local messaging](../../../doc/manual/messaging.local.md) for commands
and [Write a messaging provider](../../../doc/manual/messaging.local.tutorial.md)
for a walkthrough of the code.
