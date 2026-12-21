# Local messaging provider

`messaging-local` registers the `local` class through the public native ABI.
It connects two Chat identities on one device. The [local-sync](../local-sync/)
job calls the provider to deliver messages in both directions.

Build with ESP-IDF 6.1 and `cmake --build build --target typed_elf`. The artifact
is `solaros_native_messaging_local.library.elf`. Publish both examples in a
[signed catalog](../../../doc/manual/native-modules.md#use-a-development-repository).
SolarOS uses the catalog to discover installed `messaging-` libraries.

```mermaid
flowchart LR
    subgraph os["SolarOS"]
        apps["Chat, Contacts<br/>and Messages"] --> services["Contacts and<br/>messaging services"]
        services -->|Notifies| inbox["Inbox"]
        runtime["Job and library<br/>runtime"]
    end
    subgraph example["Example packages"]
        job["local-sync<br/>Background job"] -->|Calls poll| provider["messaging-local<br/>Provider library"]
    end
    runtime <-->|Public native ABI| job
    services <-->|Public native ABI| provider
```

See [Local messaging](../../../doc/manual/messaging.local.md) for commands
and [Write a messaging provider](../../../doc/manual/messaging.local.tutorial.md)
for a walkthrough of the code.
