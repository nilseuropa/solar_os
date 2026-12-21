# Local messaging job

Build the `typed_elf` target to produce `solaros_native_local_sync.job.elf`.
Install through a signed example catalog that also includes
[messaging-local](../messaging-local/). Installing the job installs the library.

```text
pkg install local-sync
messages add local alice
messages add local bob
messages connect alice
messages connect bob
job start local-sync
messages instances
```

Wait for both instances to show `connected`. Open `chat alice` and select
`bob`. One worker delivers messages for both instances. Running
`job stop local-sync` joins the worker and releases the library lease.
See [Local messaging](../../../doc/manual/messaging.local.md) for details.
